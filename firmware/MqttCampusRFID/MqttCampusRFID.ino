#include "CampusMqtt.h"
#include <SPI.h>
#include <MFRC522.h>
#include <mbedtls/sha256.h>
MFRC522 campusReader(42, 47);
bool campusCameraReady = false;
#include <Arduino.h>
#include "esp_camera.h"
#include <WiFi.h>

// ===========================
// Select camera model in board_config.h
// ===========================
#include "board_config.h"

// ===========================
// Enter your WiFi credentials
// ===========================
const char *ssid = "MiPi";
const char *password = "88888888";

// ===========================
// Offline MIFARE Classic 1K Wallet Layout
// Sector 1: Block 4 (Value Block - Points), Block 5 & 6 (Name up to 31 chars)
// Sector 2: Block 8 (Student Code / MSSV up to 15 chars)
// Never write Sector Trailers (Block 3, 7, 11) or Block 0!
// ===========================
constexpr byte OFFLINE_BALANCE_BLOCK = 4;
constexpr byte OFFLINE_NAME_BLOCK_1  = 5;
constexpr byte OFFLINE_NAME_BLOCK_2  = 6;
constexpr byte OFFLINE_SECTOR1_TRAILER = 7;
constexpr byte OFFLINE_MSSV_BLOCK    = 8;
constexpr byte OFFLINE_SECTOR2_TRAILER = 11;

enum OfflineAction {
  OFFLINE_READ,
  OFFLINE_WRITE,
  OFFLINE_PAY,
  OFFLINE_RESET
};

MFRC522::MIFARE_Key offlineKey;
OfflineAction pendingOfflineAction = OFFLINE_READ;
String pendingTxId = "";
String pendingName = "";
String pendingStudentCode = "";
String pendingLockedUid = "";
int32_t pendingAmount = 0;
unsigned long pendingOfflineExpiresAt = 0;
String lastTapUidHex = "";
unsigned long lastTapAt = 0;

void startCameraServer();
void setupLedFlash();

void sanitizeJsonText(const char* src, char* dst, size_t maxLen) {
  size_t j = 0;
  for (size_t i = 0; src[i] != '\0' && j < maxLen - 1; i++) {
    unsigned char c = (unsigned char)src[i];
    if (c == '"' || c == '\\' || c < 0x20) {
      dst[j++] = ' ';
    } else {
      dst[j++] = (char)c;
    }
  }
  dst[j] = '\0';
}

void formatUidHex(const uint8_t* uid, size_t size, char* out, size_t outSize) {
  size_t pos = 0;
  for (size_t i = 0; i < size && pos + 2 < outSize; i++) {
    snprintf(out + pos, outSize - pos, "%02X", uid[i]);
    pos += 2;
  }
  out[pos] = '\0';
}

char offlineResultJson[420] = {0};
bool hasOfflineResult = false;

void buildOfflineResult(const char* txId, const char* action, bool ok, bool locked, const char* uid,
                        const char* name, const char* studentCode,
                        int32_t balanceBefore, int32_t balanceAfter, int32_t amount,
                        const char* message) {
  char safeName[40];
  char safeCode[24];
  char safeMsg[96];
  char safeTx[48];
  sanitizeJsonText(name, safeName, sizeof(safeName));
  sanitizeJsonText(studentCode, safeCode, sizeof(safeCode));
  sanitizeJsonText(message, safeMsg, sizeof(safeMsg));
  sanitizeJsonText(txId, safeTx, sizeof(safeTx));

  snprintf(offlineResultJson, sizeof(offlineResultJson),
    "{\"txId\":\"%s\",\"action\":\"%s\",\"ok\":%s,\"locked\":%s,\"uid\":\"%s\",\"name\":\"%s\",\"studentCode\":\"%s\",\"balanceBefore\":%ld,\"balanceAfter\":%ld,\"amount\":%ld,\"message\":\"%s\"}",
    safeTx, action, ok ? "true" : "false", locked ? "true" : "false", uid, safeName, safeCode,
    (long)balanceBefore, (long)balanceAfter, (long)amount, safeMsg);
  hasOfflineResult = true;
}

void deriveCardKeys(const char* uidHex, MFRC522::MIFARE_Key& keyA, MFRC522::MIFARE_Key& keyB) {
  uint8_t hash[32];
  String seedA = String(CARD_MASTER_SECRET) + ":" + uidHex + ":KEYA";
  mbedtls_sha256((const unsigned char*)seedA.c_str(), seedA.length(), hash, 0);
  memcpy(keyA.keyByte, hash, 6);

  String seedB = String(CARD_MASTER_SECRET) + ":" + uidHex + ":KEYB";
  mbedtls_sha256((const unsigned char*)seedB.c_str(), seedB.length(), hash, 0);
  memcpy(keyB.keyByte, hash, 6);
}

bool reselectCard() {
  campusReader.PCD_StopCrypto1();
  byte atqa[2];
  byte atqaSize = sizeof(atqa);
  if (campusReader.PICC_WakeupA(atqa, &atqaSize) != MFRC522::STATUS_OK) {
    return false;
  }
  return campusReader.PICC_Select(&campusReader.uid, 0) == MFRC522::STATUS_OK;
}

bool authSector(byte blockAddr, MFRC522::MIFARE_Key& keyA, MFRC522::MIFARE_Key& keyB, bool needWrite, bool& usedDefaultKey) {
  if (needWrite) {
    if (campusReader.PCD_Authenticate(MFRC522::PICC_CMD_MF_AUTH_KEY_B, blockAddr, &keyB, &campusReader.uid) == MFRC522::STATUS_OK) {
      usedDefaultKey = false;
      return true;
    }
    if (!reselectCard()) return false;
    if (campusReader.PCD_Authenticate(MFRC522::PICC_CMD_MF_AUTH_KEY_A, blockAddr, &offlineKey, &campusReader.uid) == MFRC522::STATUS_OK) {
      usedDefaultKey = true;
      return true;
    }
    return false;
  } else {
    if (campusReader.PCD_Authenticate(MFRC522::PICC_CMD_MF_AUTH_KEY_A, blockAddr, &keyA, &campusReader.uid) == MFRC522::STATUS_OK) {
      usedDefaultKey = false;
      return true;
    }
    if (!reselectCard()) return false;
    if (campusReader.PCD_Authenticate(MFRC522::PICC_CMD_MF_AUTH_KEY_A, blockAddr, &offlineKey, &campusReader.uid) == MFRC522::STATUS_OK) {
      usedDefaultKey = true;
      return true;
    }
    return false;
  }
}

bool lockSectorTrailer(byte trailerBlock, byte g0, byte g1, byte g2, byte g3,
                       const MFRC522::MIFARE_Key& newKeyA, const MFRC522::MIFARE_Key& newKeyB) {
  byte trailer[16];
  memcpy(trailer, newKeyA.keyByte, 6);
  campusReader.MIFARE_SetAccessBits(&trailer[6], g0, g1, g2, g3);
  trailer[9] = 0x69;
  memcpy(&trailer[10], newKeyB.keyByte, 6);
  return campusReader.MIFARE_Write(trailerBlock, trailer, 16) == MFRC522::STATUS_OK;
}

bool unlockSectorTrailer(byte trailerBlock) {
  byte trailer[16] = {
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0x07, 0x80, 0x69,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF
  };
  return campusReader.MIFARE_Write(trailerBlock, trailer, 16) == MFRC522::STATUS_OK;
}

void handleOfflineMqttCmd(const String& cmd) {
  Serial.printf("OFFLINE_CMD: %s\n", cmd.c_str());
  if (cmd == "CANCEL") {
    pendingOfflineAction = OFFLINE_READ;
    pendingTxId = "";
    pendingName = "";
    pendingStudentCode = "";
    pendingLockedUid = "";
    pendingAmount = 0;
    return;
  }
  int p1 = cmd.indexOf('|');
  if (p1 < 0) return;
  String verb = cmd.substring(0, p1);
  if (verb == "WRITE") {
    int p2 = cmd.indexOf('|', p1 + 1);
    int p3 = p2 >= 0 ? cmd.indexOf('|', p2 + 1) : -1;
    int p4 = p3 >= 0 ? cmd.indexOf('|', p3 + 1) : -1;
    int p5 = p4 >= 0 ? cmd.indexOf('|', p4 + 1) : -1;
    if (p2 < 0 || p3 < 0 || p4 < 0) return;
    pendingTxId = cmd.substring(p1 + 1, p2);
    pendingName = cmd.substring(p2 + 1, p3);
    pendingStudentCode = cmd.substring(p3 + 1, p4);
    if (p5 >= 0) {
      pendingAmount = cmd.substring(p4 + 1, p5).toInt();
      pendingLockedUid = cmd.substring(p5 + 1);
      pendingLockedUid.trim();
    } else {
      pendingAmount = cmd.substring(p4 + 1).toInt();
      pendingLockedUid = "";
    }
    if (pendingAmount < 0) pendingAmount = 0;
    pendingOfflineAction = OFFLINE_WRITE;
    pendingOfflineExpiresAt = millis() + 90000UL;
    lastTapUidHex = "";
  } else if (verb == "PAY") {
    int p2 = cmd.indexOf('|', p1 + 1);
    if (p2 < 0) return;
    pendingTxId = cmd.substring(p1 + 1, p2);
    pendingAmount = cmd.substring(p2 + 1).toInt();
    if (pendingAmount <= 0) return;
    pendingOfflineAction = OFFLINE_PAY;
    pendingOfflineExpiresAt = millis() + 90000UL;
    lastTapUidHex = "";
  } else if (verb == "READ") {
    pendingTxId = cmd.substring(p1 + 1);
    pendingOfflineAction = OFFLINE_READ;
    pendingOfflineExpiresAt = millis() + 90000UL;
    lastTapUidHex = "";
  } else if (verb == "RESET") {
    pendingTxId = cmd.substring(p1 + 1);
    pendingOfflineAction = OFFLINE_RESET;
    pendingOfflineExpiresAt = millis() + 90000UL;
    lastTapUidHex = "";
  }
}

bool readOfflineBalance(int32_t &balance) {
  byte data[18];
  byte size = sizeof(data);
  if (campusReader.MIFARE_Read(OFFLINE_BALANCE_BLOCK, data, &size) != MFRC522::STATUS_OK) {
    return false;
  }
  for (byte i = 0; i < 4; i++) {
    if (data[i] != data[i + 8] || data[i + 4] != static_cast<byte>(~data[i])) {
      return false;
    }
  }
  if (data[12] != OFFLINE_BALANCE_BLOCK ||
      data[14] != data[12] ||
      data[13] != static_cast<byte>(~data[12]) ||
      data[15] != data[13]) {
    return false;
  }
  uint32_t raw =
      static_cast<uint32_t>(data[0]) |
      (static_cast<uint32_t>(data[1]) << 8) |
      (static_cast<uint32_t>(data[2]) << 16) |
      (static_cast<uint32_t>(data[3]) << 24);
  if (raw > 0x7FFFFFFFUL) return false;
  balance = static_cast<int32_t>(raw);
  return true;
}

bool readBlockText(byte blockAddr, char* out, size_t maxBytes) {
  byte buf[18];
  byte size = sizeof(buf);
  if (campusReader.MIFARE_Read(blockAddr, buf, &size) != MFRC522::STATUS_OK) {
    return false;
  }
  size_t copyLen = maxBytes < 16 ? maxBytes : 16;
  memcpy(out, buf, copyLen);
  return true;
}

bool writeBlockText(byte blockAddr, const char* text, size_t offset) {
  byte buf[16];
  memset(buf, 0, sizeof(buf));
  size_t textLen = strlen(text);
  if (offset < textLen) {
    size_t remain = textLen - offset;
    size_t copyLen = remain < 16 ? remain : 16;
    memcpy(buf, text + offset, copyLen);
  }
  return campusReader.MIFARE_Write(blockAddr, buf, 16) == MFRC522::STATUS_OK;
}

bool readOfflineProfile(char* nameOut, size_t nameSize, char* codeOut, size_t codeSize) {
  memset(nameOut, 0, nameSize);
  memset(codeOut, 0, codeSize);
  if (campusReader.PCD_Authenticate(MFRC522::PICC_CMD_MF_AUTH_KEY_A, OFFLINE_NAME_BLOCK_1, &offlineKey, &campusReader.uid) == MFRC522::STATUS_OK) {
    char b1[17] = {0}, b2[17] = {0};
    if (readBlockText(OFFLINE_NAME_BLOCK_1, b1, 16)) {
      readBlockText(OFFLINE_NAME_BLOCK_2, b2, 16);
      snprintf(nameOut, nameSize, "%.*s%.*s", 16, b1, 16, b2);
    }
  }
  if (campusReader.PCD_Authenticate(MFRC522::PICC_CMD_MF_AUTH_KEY_A, OFFLINE_MSSV_BLOCK, &offlineKey, &campusReader.uid) == MFRC522::STATUS_OK) {
    char c1[17] = {0};
    if (readBlockText(OFFLINE_MSSV_BLOCK, c1, 16)) {
      snprintf(codeOut, codeSize, "%.*s", 16, c1);
    }
  }
  return true;
}

void processOfflineCard() {
  hasOfflineResult = false;
  if (pendingOfflineAction != OFFLINE_READ && (long)(millis() - pendingOfflineExpiresAt) > 0) {
    pendingOfflineAction = OFFLINE_READ;
  }
  OfflineAction action = pendingOfflineAction;
  String txId = pendingTxId;
  String reqName = pendingName;
  String reqCode = pendingStudentCode;
  String lockedUid = pendingLockedUid;
  int32_t reqAmount = pendingAmount;

  // One-shot reset so card never gets charged/overwritten twice accidentally
  pendingOfflineAction = OFFLINE_READ;
  pendingTxId = "";
  pendingLockedUid = "";

  const char* actionStr = action == OFFLINE_WRITE ? "WRITE" : (action == OFFLINE_PAY ? "PAY" : (action == OFFLINE_RESET ? "RESET" : "READ"));
  char uidHex[24] = {0};
  formatUidHex(campusReader.uid.uidByte, campusReader.uid.size, uidHex, sizeof(uidHex));

  MFRC522::PICC_Type piccType = campusReader.PICC_GetType(campusReader.uid.sak);
  if (piccType != MFRC522::PICC_TYPE_MIFARE_1K) {
    buildOfflineResult(txId.c_str(), actionStr, false, false, uidHex, "", "", 0, 0, reqAmount, "The khong phai MIFARE Classic 1K");
    return;
  }

  MFRC522::MIFARE_Key cardKeyA, cardKeyB;
  deriveCardKeys(uidHex, cardKeyA, cardKeyB);
  bool s1Default = false;
  bool s2Default = false;

  if (action == OFFLINE_RESET) {
    if (!authSector(OFFLINE_SECTOR2_TRAILER, cardKeyA, cardKeyB, true, s2Default)) {
      buildOfflineResult(txId.c_str(), "RESET", false, true, uidHex, "", "", 0, 0, 0, "Tu choi mo khoa! Sai Key B bao mat tren Sector 2.");
      return;
    }
    writeBlockText(OFFLINE_MSSV_BLOCK, "", 0);
    if (!s2Default) {
      unlockSectorTrailer(OFFLINE_SECTOR2_TRAILER);
    }

    if (!authSector(OFFLINE_SECTOR1_TRAILER, cardKeyA, cardKeyB, true, s1Default)) {
      buildOfflineResult(txId.c_str(), "RESET", false, true, uidHex, "", "", 0, 0, 0, "Tu choi mo khoa! Sai Key B bao mat tren Sector 1.");
      return;
    }
    writeBlockText(OFFLINE_BALANCE_BLOCK, "", 0);
    writeBlockText(OFFLINE_NAME_BLOCK_1, "", 0);
    writeBlockText(OFFLINE_NAME_BLOCK_2, "", 0);
    if (!s1Default) {
      unlockSectorTrailer(OFFLINE_SECTOR1_TRAILER);
    }
    buildOfflineResult(txId.c_str(), "RESET", true, false, uidHex, "", "", 0, 0, 0, "Da mo khoa bao mat & xoa trang the ve mac dinh.");
    return;
  }

  if (action == OFFLINE_WRITE) {
    if (lockedUid.length() > 0 && !lockedUid.equalsIgnoreCase(uidHex)) {
      char err[96];
      snprintf(err, sizeof(err), "MSSV %s da thuoc ve the UID %s! Khong the ghi len the nay.", reqCode.c_str(), lockedUid.c_str());
      buildOfflineResult(txId.c_str(), "WRITE", false, true, uidHex, "", reqCode.c_str(), 0, 0, reqAmount, err);
      return;
    }

    if (!authSector(OFFLINE_MSSV_BLOCK, cardKeyA, cardKeyB, true, s2Default)) {
      buildOfflineResult(txId.c_str(), "WRITE", false, true, uidHex, "", "", 0, 0, reqAmount, "Tu choi ghi! The da bi khoa boi he thong khac (sai Key B Sector 2).");
      return;
    }
    if (!writeBlockText(OFFLINE_MSSV_BLOCK, reqCode.c_str(), 0)) {
      buildOfflineResult(txId.c_str(), "WRITE", false, !s2Default, uidHex, reqName.c_str(), "", 0, 0, reqAmount, "Ghi MSSV vao Sector 2 that bai");
      return;
    }
    if (s2Default) {
      if (!lockSectorTrailer(OFFLINE_SECTOR2_TRAILER, 4, 0, 0, 3, cardKeyA, cardKeyB)) {
        buildOfflineResult(txId.c_str(), "WRITE", false, false, uidHex, reqName.c_str(), reqCode.c_str(), 0, 0, reqAmount, "Khoa bao mat Key A/B Sector 2 that bai");
        return;
      }
      s2Default = false;
    }

    if (!authSector(OFFLINE_BALANCE_BLOCK, cardKeyA, cardKeyB, true, s1Default)) {
      buildOfflineResult(txId.c_str(), "WRITE", false, true, uidHex, "", "", 0, 0, reqAmount, "Tu choi ghi! The da bi khoa boi he thong khac (sai Key B Sector 1).");
      return;
    }
    if (campusReader.MIFARE_SetValue(OFFLINE_BALANCE_BLOCK, reqAmount) != MFRC522::STATUS_OK) {
      buildOfflineResult(txId.c_str(), "WRITE", false, !s1Default, uidHex, "", "", 0, 0, reqAmount, "Ghi so point vao Value Block that bai");
      return;
    }
    int32_t verified = 0;
    if (!readOfflineBalance(verified) || verified != reqAmount) {
      buildOfflineResult(txId.c_str(), "WRITE", false, !s1Default, uidHex, "", "", 0, 0, reqAmount, "Chua xac nhan duoc so du sau khi ghi");
      return;
    }
    if (!writeBlockText(OFFLINE_NAME_BLOCK_1, reqName.c_str(), 0) ||
        !writeBlockText(OFFLINE_NAME_BLOCK_2, reqName.c_str(), 16)) {
      buildOfflineResult(txId.c_str(), "WRITE", false, !s1Default, uidHex, "", "", 0, verified, reqAmount, "Ghi ten sinh vien vao the that bai");
      return;
    }
    if (s1Default) {
      if (!lockSectorTrailer(OFFLINE_SECTOR1_TRAILER, 6, 4, 4, 3, cardKeyA, cardKeyB)) {
        buildOfflineResult(txId.c_str(), "WRITE", false, false, uidHex, reqName.c_str(), reqCode.c_str(), 0, verified, reqAmount, "Khoa bao mat Key A/B Sector 1 that bai");
        return;
      }
      s1Default = false;
    }

    char nameOut[34] = {0}, codeOut[18] = {0};
    snprintf(nameOut, sizeof(nameOut), "%s", reqName.c_str());
    snprintf(codeOut, sizeof(codeOut), "%s", reqCode.c_str());
    buildOfflineResult(txId.c_str(), "WRITE", true, true, uidHex, nameOut, codeOut, 0, verified, reqAmount, "Ghi & khoa bao mat Key A/B (chi he thong nay ghi duoc) thanh cong");
    return;
  }

  // READ or PAY: authenticate Sector 2 (MSSV) then Sector 1 (Name + Balance + Decrement)
  char nameOut[34] = {0}, codeOut[18] = {0};
  if (authSector(OFFLINE_MSSV_BLOCK, cardKeyA, cardKeyB, false, s2Default)) {
    char c1[17] = {0};
    if (readBlockText(OFFLINE_MSSV_BLOCK, c1, 16)) {
      snprintf(codeOut, sizeof(codeOut), "%.*s", 16, c1);
    }
  } else {
    reselectCard();
  }

  if (!authSector(OFFLINE_BALANCE_BLOCK, cardKeyA, cardKeyB, false, s1Default)) {
    buildOfflineResult(txId.c_str(), actionStr, false, false, uidHex, nameOut, codeOut, 0, 0, reqAmount, "Xac thuc bao mat that bai! The khong thuoc he thong nay.");
    return;
  }

  char b1[17] = {0}, b2[17] = {0};
  if (readBlockText(OFFLINE_NAME_BLOCK_1, b1, 16)) {
    readBlockText(OFFLINE_NAME_BLOCK_2, b2, 16);
    snprintf(nameOut, sizeof(nameOut), "%.*s%.*s", 16, b1, 16, b2);
  }

  int32_t before = 0;
  if (!readOfflineBalance(before)) {
    buildOfflineResult(txId.c_str(), actionStr, false, !s1Default, uidHex, nameOut, codeOut, 0, 0, reqAmount, "The chua duoc khoi tao du lieu offline");
    return;
  }

  if (action == OFFLINE_READ) {
    buildOfflineResult(txId.c_str(), "READ", true, !s1Default, uidHex, nameOut, codeOut, before, before, 0,
      s1Default ? "Doc the thanh cong (Canh bao: The chua khoa bao mat)" : "Doc the bao mat thanh cong (Da khoa Key A/B theo UID)");
    return;
  }

  // OFFLINE_PAY: ESP32 checks balance locally and deducts directly on card
  if (before < reqAmount) {
    buildOfflineResult(txId.c_str(), "PAY", false, !s1Default, uidHex, nameOut, codeOut, before, before, reqAmount, "So du tren the khong du de thanh toan");
    return;
  }

  if (campusReader.MIFARE_Decrement(OFFLINE_BALANCE_BLOCK, reqAmount) != MFRC522::STATUS_OK) {
    buildOfflineResult(txId.c_str(), "PAY", false, !s1Default, uidHex, nameOut, codeOut, before, before, reqAmount, "Lenh tru tien (Decrement) that bai");
    return;
  }

  if (campusReader.MIFARE_Transfer(OFFLINE_BALANCE_BLOCK) != MFRC522::STATUS_OK) {
    buildOfflineResult(txId.c_str(), "PAY", false, !s1Default, uidHex, nameOut, codeOut, before, before, reqAmount, "Luu giao dich (Transfer) chua xac nhan, hay doc lai the");
    return;
  }

  int32_t after = 0;
  if (!readOfflineBalance(after) || after != before - reqAmount) {
    buildOfflineResult(txId.c_str(), "PAY", false, !s1Default, uidHex, nameOut, codeOut, before, after, reqAmount, "Chua xac nhan duoc so du sau khi tru");
    return;
  }

  buildOfflineResult(txId.c_str(), "PAY", true, !s1Default, uidHex, nameOut, codeOut, before, after, reqAmount, "Thanh toan offline tru truc tiep thanh cong");
}

void setup() {
  Serial.begin(115200);
  SPI.begin(39, 40, 41, 42);
  campusReader.PCD_Init();
  campusReader.PCD_DumpVersionToSerial();
  for (byte i = 0; i < 6; i++) {
    offlineKey.keyByte[i] = 0xFF;
  }
  Serial.setDebugOutput(true);
  Serial.println();

  camera_config_t config;
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer = LEDC_TIMER_0;
  config.pin_d0 = Y2_GPIO_NUM;
  config.pin_d1 = Y3_GPIO_NUM;
  config.pin_d2 = Y4_GPIO_NUM;
  config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d4 = Y6_GPIO_NUM;
  config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d6 = Y8_GPIO_NUM;
  config.pin_d7 = Y9_GPIO_NUM;
  config.pin_xclk = XCLK_GPIO_NUM;
  config.pin_pclk = PCLK_GPIO_NUM;
  config.pin_vsync = VSYNC_GPIO_NUM;
  config.pin_href = HREF_GPIO_NUM;
  config.pin_sccb_sda = SIOD_GPIO_NUM;
  config.pin_sccb_scl = SIOC_GPIO_NUM;
  config.pin_pwdn = PWDN_GPIO_NUM;
  config.pin_reset = RESET_GPIO_NUM;
  config.xclk_freq_hz = 20000000;
  config.frame_size = FRAMESIZE_UXGA;
  config.pixel_format = PIXFORMAT_JPEG;  // for streaming
  //config.pixel_format = PIXFORMAT_RGB565; // for face detection/recognition
  config.grab_mode = CAMERA_GRAB_WHEN_EMPTY;
  config.fb_location = CAMERA_FB_IN_PSRAM;
  config.jpeg_quality = 12;
  config.fb_count = 1;

  // if PSRAM IC present, init with UXGA resolution and higher JPEG quality
  //                      for larger pre-allocated frame buffer.
  if (config.pixel_format == PIXFORMAT_JPEG) {
    if (psramFound()) {
      config.jpeg_quality = 10;
      config.fb_count = 2;
      config.grab_mode = CAMERA_GRAB_LATEST;
    } else {
      // Limit the frame size when PSRAM is not available
      config.frame_size = FRAMESIZE_SVGA;
      config.fb_location = CAMERA_FB_IN_DRAM;
    }
  } else {
    // Best option for face detection/recognition
    config.frame_size = FRAMESIZE_240X240;
#if CONFIG_IDF_TARGET_ESP32S3
    config.fb_count = 2;
#endif
  }

#if defined(CAMERA_MODEL_ESP_EYE)
  pinMode(13, INPUT_PULLUP);
  pinMode(14, INPUT_PULLUP);
#endif

  // camera init
  esp_err_t err = esp_camera_init(&config);
  if (err != ESP_OK) {
    Serial.printf("Camera init failed with error 0x%x", err);
    return;
  }

  sensor_t *s = esp_camera_sensor_get();
  // initial sensors are flipped vertically and colors are a bit saturated
  if (s->id.PID == OV3660_PID) {
    s->set_vflip(s, 1);        // flip it back
    s->set_brightness(s, 1);   // up the brightness just a bit
    s->set_saturation(s, -2);  // lower the saturation
  }
  // drop down frame size for higher initial frame rate
  if (config.pixel_format == PIXFORMAT_JPEG) {
    s->set_framesize(s, FRAMESIZE_QVGA);
  }

#if defined(CAMERA_MODEL_M5STACK_WIDE) || defined(CAMERA_MODEL_M5STACK_ESP32CAM)
  s->set_vflip(s, 1);
  s->set_hmirror(s, 1);
#endif

#if defined(CAMERA_MODEL_ESP32S3_EYE)
  s->set_vflip(s, 1);
#endif

// Setup LED FLash if LED pin is defined in camera_pins.h
#if defined(LED_GPIO_NUM)
  setupLedFlash();
#endif

  WiFi.begin(ssid, password);
  WiFi.setSleep(false);
  beginCampusMqtt();

  campusCameraReady = true;
}

void loop() {
  static bool serverStarted = false;
  if (campusCameraReady && !serverStarted && WiFi.status() == WL_CONNECTED) {
    startCameraServer();
    serverStarted = true;
    Serial.print("Camera Ready! http://");
    Serial.println(WiFi.localIP());
  }
  pollCampusMqtt(serverStarted);
  static unsigned long lastReaderCheck = 0;
  if (millis() - lastReaderCheck >= 5000) {
    byte ver = campusReader.PCD_ReadRegister(MFRC522::VersionReg);
    if (ver == 0x00 || ver == 0xFF) {
      campusReader.PCD_Init();
    }
    lastReaderCheck = millis();
  }
  if (campusReader.PICC_IsNewCardPresent() && campusReader.PICC_ReadCardSerial()) {
    char uidHex[24] = {0};
    formatUidHex(campusReader.uid.uidByte, campusReader.uid.size, uidHex, sizeof(uidHex));
    unsigned long nowMs = millis();
    if (lastTapUidHex == uidHex && (nowMs - lastTapAt) < 1500UL) {
      campusReader.PICC_HaltA();
      campusReader.PCD_StopCrypto1();
      delay(5);
      return;
    }
    lastTapUidHex = uidHex;
    lastTapAt = nowMs;

    processOfflineCard();
    campusReader.PICC_HaltA();
    campusReader.PCD_StopCrypto1();

    if (hasOfflineResult) {
      publishCampusMqtt("/offline-result", offlineResultJson, 0);
      Serial.printf("OFFLINE_RESULT: %s\n", offlineResultJson);
      hasOfflineResult = false;
    }
    publishCampusTap(campusReader.uid.uidByte, campusReader.uid.size);
    Serial.printf("UID=%s\n", uidHex);
  }
  delay(5);
}
