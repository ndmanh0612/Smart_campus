import 'dart:async';
import 'package:flutter/material.dart';
import '../core/campus_api.dart';
import 'shared.dart';

class OfflineCardDemoPage extends StatefulWidget {
  final CampusApi api;
  const OfflineCardDemoPage(this.api, {super.key});

  @override
  State<OfflineCardDemoPage> createState() => _OfflineCardDemoPageState();
}

class _OfflineCardDemoPageState extends State<OfflineCardDemoPage> {
  final nameCtrl = TextEditingController(text: 'Nguyen Van A');
  final codeCtrl = TextEditingController(text: 'SV2126001');
  final initPointsCtrl = TextEditingController(text: '50000');
  final payAmountCtrl = TextEditingController(text: '3000');

  Timer? _pollTimer;
  bool _busy = false;
  bool _fetching = false;
  Map<String, dynamic>? _latest;
  List<Map<String, dynamic>> _history = [];
  Map<String, dynamic>? _pendingCmd;

  @override
  void initState() {
    super.initState();
    unawaited(_fetchStatus());
    _pollTimer = Timer.periodic(
      const Duration(milliseconds: 300),
      (_) => unawaited(_fetchStatus()),
    );
  }

  @override
  void dispose() {
    _pollTimer?.cancel();
    nameCtrl.dispose();
    codeCtrl.dispose();
    initPointsCtrl.dispose();
    payAmountCtrl.dispose();
    super.dispose();
  }

  Future<void> _fetchStatus() async {
    if (_fetching) return;
    _fetching = true;
    try {
      final data = await widget.api.request('/offline-card/status');
      if (!mounted || data is! Map) return;
      setState(() {
        _latest = data['latest'] is Map
            ? Map<String, dynamic>.from(data['latest'] as Map)
            : null;
        _pendingCmd = data['pendingCmd'] is Map
            ? Map<String, dynamic>.from(data['pendingCmd'] as Map)
            : null;
        _history = (data['history'] as List? ?? [])
            .whereType<Map>()
            .map((e) => Map<String, dynamic>.from(e))
            .toList();
      });
    } catch (_) {
    } finally {
      _fetching = false;
    }
  }

  Future<void> _armWrite() async {
    final name = nameCtrl.text.trim();
    final code = codeCtrl.text.trim();
    final pts = int.tryParse(initPointsCtrl.text.trim());
    if (name.isEmpty || code.isEmpty || pts == null || pts < 0) {
      ScaffoldMessenger.of(context).showSnackBar(
        const SnackBar(
          content: Text('Vui lòng nhập đủ Tên, MSSV và Số point hợp lệ (>= 0).'),
        ),
      );
      return;
    }
    setState(() => _busy = true);
    try {
      await widget.api.request(
        '/offline-card/write',
        method: 'POST',
        body: {'name': name, 'studentCode': code, 'points': pts},
      );
      await _fetchStatus();
      if (mounted) {
        success(context, 'Đã gửi lệnh! Hãy chạm thẻ vào ESP32 để ghi dữ liệu.');
      }
    } catch (e) {
      if (mounted) {
        ScaffoldMessenger.of(context).showSnackBar(
          SnackBar(content: Text('Lỗi: $e'), backgroundColor: Colors.red),
        );
      }
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  Future<void> _armPay() async {
    final amount = int.tryParse(payAmountCtrl.text.trim());
    if (amount == null || amount <= 0) {
      ScaffoldMessenger.of(context).showSnackBar(
        const SnackBar(content: Text('Nhập số point cần thanh toán (> 0).')),
      );
      return;
    }
    setState(() => _busy = true);
    try {
      await widget.api.request(
        '/offline-card/pay',
        method: 'POST',
        body: {'amount': amount},
      );
      await _fetchStatus();
      if (mounted) {
        success(
          context,
          'Đã bật chế độ thanh toán! Chạm thẻ vào ESP32 để trừ trực tiếp.',
        );
      }
    } catch (e) {
      if (mounted) {
        ScaffoldMessenger.of(context).showSnackBar(
          SnackBar(content: Text('Lỗi: $e'), backgroundColor: Colors.red),
        );
      }
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  Future<void> _armRead() async {
    setState(() => _busy = true);
    try {
      await widget.api.request('/offline-card/read', method: 'POST', body: {});
      await _fetchStatus();
      if (mounted) {
        success(
          context,
          'Đã bật chế độ đọc thẻ! Hãy chạm thẻ vào ESP32 để xem dữ liệu lưu trong thẻ.',
        );
      }
    } catch (e) {
      if (mounted) {
        ScaffoldMessenger.of(context).showSnackBar(
          SnackBar(content: Text('Lỗi: $e'), backgroundColor: Colors.red),
        );
      }
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  Future<void> _armReset() async {
    setState(() => _busy = true);
    try {
      await widget.api.request('/offline-card/reset', method: 'POST', body: {});
      await _fetchStatus();
      if (mounted) {
        success(
          context,
          'Đã bật chế độ mở khóa! Chạm thẻ vào ESP32 để xác thực Key B và reset về mặc định.',
        );
      }
    } catch (e) {
      if (mounted) {
        ScaffoldMessenger.of(context).showSnackBar(
          SnackBar(content: Text('Lỗi: $e'), backgroundColor: Colors.red),
        );
      }
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  Future<void> _cancelPending() async {
    await widget.api.request('/offline-card/cancel', method: 'POST', body: {});
    await _fetchStatus();
  }

  Future<void> _clearHistory() async {
    await widget.api.request('/offline-card/clear', method: 'POST', body: {});
    await _fetchStatus();
  }

  String _actionLabel(String? action) {
    switch (action) {
      case 'WRITE':
        return 'Ghi thẻ';
      case 'PAY':
        return 'Thanh toán';
      case 'RESET':
        return 'Mở khóa / Reset';
      default:
        return 'Đọc thẻ';
    }
  }

  @override
  Widget build(BuildContext context) {
    final pending = _pendingCmd;
    final latest = _latest;

    return SingleChildScrollView(
      padding: const EdgeInsets.all(24),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          const SectionTitle(
            'Demo thẻ RFID Offline (Lưu trực tiếp trên thẻ)',
            'ESP32 tự đọc/ghi Tên, MSSV và kiểm tra & trừ Point trực tiếp trên Value Block của thẻ MIFARE Classic 1K. Bảo mật bằng Key A/B riêng theo UID (SHA-256) và Access Bits.',
          ),
          Container(
            padding: const EdgeInsets.all(14),
            margin: const EdgeInsets.only(bottom: 18),
            decoration: BoxDecoration(
              color: const Color(0xfff0fdfa),
              border: Border.all(color: const Color(0xff5eead4)),
              borderRadius: BorderRadius.circular(12),
            ),
            child: const Row(
              children: [
                Icon(Icons.verified_user_outlined, color: Color(0xff0f766e)),
                SizedBox(width: 12),
                Expanded(
                  child: Text(
                    'Bảo mật phần cứng MIFARE Classic 1K: Khi ghi thẻ, ESP32 tự tính Key A & Key B riêng theo UID thẻ (SHA-256 + Master Secret) và khóa Access Bits Sector 1 & 2. Chỉ hệ thống có Key B mới có quyền ghi/nạp/xóa thẻ; thiết bị ngoài hoặc app NFC dùng key mặc định sẽ bị từ chối.',
                    style: TextStyle(fontSize: 13, color: Color(0xff134e4a)),
                  ),
                ),
              ],
            ),
          ),
          if (pending != null) ...[
            Container(
              padding: const EdgeInsets.all(16),
              decoration: BoxDecoration(
                color: const Color(0xfffffbeb),
                border: Border.all(color: const Color(0xfff59e0b)),
                borderRadius: BorderRadius.circular(14),
              ),
              child: Row(
                children: [
                  const SizedBox(
                    width: 24,
                    height: 24,
                    child: CircularProgressIndicator(strokeWidth: 2.5),
                  ),
                  const SizedBox(width: 14),
                  Expanded(
                    child: Text(
                          pending['action'] == 'WRITE'
                          ? 'ĐANG CHỜ CHẠM THẺ ĐỂ GHI & KHÓA BẢO MẬT: ${pending['name']} (${pending['studentCode']}) — ${pointText(pending['amount'])}'
                          : pending['action'] == 'READ'
                          ? 'ĐANG CHỜ CHẠM THẺ ĐỂ ĐỌC DỮ LIỆU TRONG THẺ (Chỉ đọc chip MIFARE 1K)'
                          : pending['action'] == 'RESET'
                          ? 'ĐANG CHỜ CHẠM THẺ ĐỂ MỞ KHÓA KEY B & XÓA TRẮNG VỀ MẶC ĐỊNH'
                          : 'ĐANG CHỜ CHẠM THẺ ĐỂ THANH TOÁN OFFLINE: Trừ ${pointText(pending['amount'])} trực tiếp trên thẻ',
                      style: const TextStyle(
                        fontWeight: FontWeight.w700,
                        color: Color(0xff92400e),
                      ),
                    ),
                  ),
                  const SizedBox(width: 12),
                  OutlinedButton(
                    onPressed: _cancelPending,
                    child: const Text('Hủy lệnh'),
                  ),
                ],
              ),
            ),
            const SizedBox(height: 20),
          ],
          LayoutBuilder(
            builder: (context, constraints) {
              final twoCols = constraints.maxWidth >= 900;
              final writeCard = Surface(
                title: '1. Ghi Tên, MSSV & Point vào thẻ',
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.stretch,
                  children: [
                    TextField(
                      controller: nameCtrl,
                      maxLength: 31,
                      decoration: const InputDecoration(
                        labelText: 'Tên sinh viên (tối đa 31 ký tự)',
                        prefixIcon: Icon(Icons.person_outline),
                        counterText: '',
                      ),
                    ),
                    const SizedBox(height: 12),
                    TextField(
                      controller: codeCtrl,
                      maxLength: 15,
                      decoration: const InputDecoration(
                        labelText: 'Mã số sinh viên (MSSV)',
                        prefixIcon: Icon(Icons.badge_outlined),
                        counterText: '',
                      ),
                    ),
                    const SizedBox(height: 12),
                    TextField(
                      controller: initPointsCtrl,
                      keyboardType: TextInputType.number,
                      decoration: const InputDecoration(
                        labelText: 'Số point nạp vào thẻ',
                        prefixIcon: Icon(Icons.savings_outlined),
                      ),
                    ),
                    const SizedBox(height: 10),
                    Wrap(
                      spacing: 8,
                      runSpacing: 8,
                      children: [10000, 50000, 100000]
                          .map(
                            (v) => ActionChip(
                              label: Text(pointText(v)),
                              onPressed: () =>
                                  initPointsCtrl.text = v.toString(),
                            ),
                          )
                          .toList(),
                    ),
                    const Text(
                      'Lưu ý: Tên có thể giống nhau, MSSV không trùng giữa 2 thẻ khác nhau (có thể ghi đè MSSV mới lên cùng thẻ để test).',
                      style: TextStyle(color: Color(0xff64748b), fontSize: 12),
                    ),
                    const SizedBox(height: 12),
                    FilledButton.icon(
                      onPressed: _busy ? null : _armWrite,
                      icon: const Icon(Icons.edit_note),
                      label: const Text('Sẵn sàng ghi thẻ (Chạm thẻ lên ESP32)'),
                    ),
                  ],
                ),
              );

              final payCard = Surface(
                title: '2. Tap thẻ thanh toán & trừ trực tiếp',
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.stretch,
                  children: [
                    const Text(
                      'ESP32 sẽ tự đọc số dư trên thẻ, kiểm tra đủ tiền hay không rồi trừ trực tiếp vào bộ nhớ thẻ (offline).',
                      style: TextStyle(color: Color(0xff64748b), fontSize: 13),
                    ),
                    const SizedBox(height: 14),
                    TextField(
                      controller: payAmountCtrl,
                      keyboardType: TextInputType.number,
                      decoration: const InputDecoration(
                        labelText: 'Số point cần trừ',
                        prefixIcon: Icon(Icons.payments_outlined),
                      ),
                    ),
                    const SizedBox(height: 10),
                    Wrap(
                      spacing: 8,
                      runSpacing: 8,
                      children: [3000, 5000, 15000, 25000]
                          .map(
                            (v) => ActionChip(
                              label: Text('-${pointText(v)}'),
                              onPressed: () =>
                                  payAmountCtrl.text = v.toString(),
                            ),
                          )
                          .toList(),
                    ),
                    const SizedBox(height: 24),
                    FilledButton.icon(
                      style: FilledButton.styleFrom(
                        backgroundColor: const Color(0xff0f766e),
                      ),
                      onPressed: _busy ? null : _armPay,
                      icon: const Icon(Icons.nfc),
                      label: const Text('Sẵn sàng thanh toán (Tap thẻ để trừ)'),
                    ),
                  ],
                ),
              );

              if (twoCols) {
                return Row(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Expanded(child: writeCard),
                    const SizedBox(width: 20),
                    Expanded(child: payCard),
                  ],
                );
              }
              return Column(
                children: [
                  writeCard,
                  const SizedBox(height: 20),
                  payCard,
                ],
              );
            },
          ),
          const SizedBox(height: 20),
          Surface(
            title: '3. Đọc dữ liệu đang lưu trong thẻ (Chỉ đọc trong thẻ)',
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Wrap(
                  spacing: 12,
                  runSpacing: 12,
                  crossAxisAlignment: WrapCrossAlignment.center,
                  children: [
                    FilledButton.tonalIcon(
                      onPressed: _busy ? null : _armRead,
                      icon: const Icon(Icons.nfc),
                      label: const Text('Đọc thẻ (Chỉ đọc dữ liệu trong thẻ)'),
                    ),
                    OutlinedButton.icon(
                      onPressed: _busy ? null : _armReset,
                      icon: const Icon(Icons.lock_open_outlined),
                      label: const Text('Mở khóa / Reset thẻ về mặc định'),
                    ),
                    const Text(
                      'Chỉ đọc trực tiếp các block lưu trên chip thẻ MIFARE 1K (UID, Block 4, Block 5-6, Block 8), không lấy từ máy chủ.',
                      style: TextStyle(color: Color(0xff64748b), fontSize: 13),
                    ),
                  ],
                ),
                const SizedBox(height: 16),
                if (latest == null)
                  const Padding(
                    padding: EdgeInsets.symmetric(vertical: 8),
                    child: Text(
                      'Chưa có lượt chạm thẻ nào trong phiên này. Hãy bấm "Đọc thẻ" rồi chạm thẻ MIFARE 1K vào đầu đọc ESP32.',
                      style: TextStyle(color: Color(0xff64748b)),
                    ),
                  )
                else ...[
                      Container(
                        padding: const EdgeInsets.all(14),
                        decoration: BoxDecoration(
                          color: latest['ok'] == true
                              ? const Color(0xffecfdf5)
                              : const Color(0xfffef2f2),
                          borderRadius: BorderRadius.circular(12),
                          border: Border.all(
                            color: latest['ok'] == true
                                ? const Color(0xff10b981)
                                : const Color(0xffef4444),
                          ),
                        ),
                        child: Row(
                          children: [
                            Icon(
                              latest['ok'] == true
                                  ? Icons.check_circle
                                  : Icons.error,
                              color: latest['ok'] == true
                                  ? const Color(0xff059669)
                                  : const Color(0xffdc2626),
                            ),
                            const SizedBox(width: 12),
                            Expanded(
                              child: Text(
                                '[${_actionLabel(latest['action']?.toString())}] ${latest['message'] ?? ''}',
                                style: TextStyle(
                                  fontWeight: FontWeight.w700,
                                  color: latest['ok'] == true
                                      ? const Color(0xff065f46)
                                      : const Color(0xff991b1b),
                                ),
                              ),
                            ),
                            Text(
                              display(latest['receivedAt']),
                              style: const TextStyle(
                                color: Color(0xff64748b),
                                fontSize: 12,
                              ),
                            ),
                          ],
                        ),
                      ),
                      const SizedBox(height: 16),
                      Wrap(
                        spacing: 24,
                        runSpacing: 12,
                        children: [
                          _infoTile('UID thẻ', latest['uid']?.toString() ?? '—'),
                          _infoTile(
                            'Block 5-6 • Tên trên thẻ',
                            (latest['name']?.toString().isNotEmpty ?? false)
                                ? latest['name'].toString()
                                : '—',
                          ),
                          _infoTile(
                            'Block 8 • MSSV trên thẻ',
                            (latest['studentCode']?.toString().isNotEmpty ??
                                    false)
                                ? latest['studentCode'].toString()
                                : '—',
                          ),
                          _infoTile(
                            'Số dư trước',
                            pointText(latest['balanceBefore']),
                          ),
                          _infoTile(
                            'Block 4 • Point trong thẻ',
                            pointText(latest['balanceAfter']),
                            highlight: true,
                          ),
                          _infoTile(
                            'Trạng thái bảo mật',
                            latest['locked'] == true
                                ? 'Đã khóa Key A/B (Theo UID)'
                                : 'Chưa khóa (Key mặc định)',
                            highlight: latest['locked'] == true,
                          ),
                        ],
                      ),
                    ],
                  ],
            ),
          ),
          const SizedBox(height: 20),
          Surface(
            title: 'Lịch sử giao dịch thẻ offline',
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                if (_history.isNotEmpty)
                  Align(
                    alignment: Alignment.centerRight,
                    child: TextButton.icon(
                      onPressed: _clearHistory,
                      icon: const Icon(Icons.delete_outline, size: 18),
                      label: const Text('Xóa lịch sử hiển thị'),
                    ),
                  ),
                if (_history.isEmpty)
                  const Text(
                    'Chưa có giao dịch nào.',
                    style: TextStyle(color: Color(0xff64748b)),
                  )
                else
                  ..._history.map(
                    (item) => ListTile(
                      contentPadding: EdgeInsets.zero,
                      leading: Icon(
                        item['ok'] == true
                            ? Icons.check_circle_outline
                            : Icons.cancel_outlined,
                        color: item['ok'] == true ? Colors.teal : Colors.red,
                      ),
                      title: Text(
                        '${_actionLabel(item['action']?.toString())} • ${item['name'] ?? '—'} (${item['studentCode'] ?? '—'}) • UID: ${item['uid'] ?? '—'}',
                        style: const TextStyle(fontWeight: FontWeight.w600),
                      ),
                      subtitle: Text(
                        '${item['message'] ?? ''} | Trước: ${pointText(item['balanceBefore'])} → Sau: ${pointText(item['balanceAfter'])}',
                      ),
                      trailing: Text(
                        display(item['receivedAt']),
                        style: const TextStyle(
                          fontSize: 12,
                          color: Color(0xff64748b),
                        ),
                      ),
                    ),
                  ),
              ],
            ),
          ),
        ],
      ),
    );
  }

  Widget _infoTile(String label, String value, {bool highlight = false}) {
    return Container(
      padding: const EdgeInsets.symmetric(horizontal: 14, vertical: 10),
      decoration: BoxDecoration(
        color: highlight ? const Color(0xffccfbf1) : const Color(0xfff1f5f9),
        borderRadius: BorderRadius.circular(10),
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        mainAxisSize: MainAxisSize.min,
        children: [
          Text(
            label,
            style: const TextStyle(fontSize: 12, color: Color(0xff475569)),
          ),
          const SizedBox(height: 4),
          Text(
            value,
            style: TextStyle(
              fontSize: 16,
              fontWeight: FontWeight.w800,
              color: highlight
                  ? const Color(0xff0f766e)
                  : const Color(0xff0f172a),
            ),
          ),
        ],
      ),
    );
  }
}
