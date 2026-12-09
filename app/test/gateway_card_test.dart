import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:google_fonts/google_fonts.dart';
import 'package:wx_station/models/gateway_status.dart';
import 'package:wx_station/widgets/gateway_card.dart';

void main() {
  // No font downloads in tests; text falls back to the default font.
  GoogleFonts.config.allowRuntimeFetching = false;

  final uploaded = DateTime.fromMillisecondsSinceEpoch(1796846912052);

  GatewayStatus status({String level = 'KUNING', String mode = 'GATEWAY', Object? eta = 594}) =>
      GatewayStatus.fromMap({
        'os': 'QNX 8.0',
        'node_id': 1,
        'level': level,
        'level_num': 1,
        'source': 'predictive',
        'rise_cm_min': 4.0,
        'eta_merah_s': eta,
        'node_mode': mode,
        'node_seq': 1732,
        'decisions': 1234,
        'deadline_misses': 0,
        'deadline_us': 10000,
        'latency_p99_us': 359,
        'latency_max_us': 1336,
        'uptime_s': 718,
        'updated_at': uploaded.millisecondsSinceEpoch,
      })!;

  Future<void> show(WidgetTester tester, GatewayStatus? s, Duration sinceUpload) async {
    await tester.pumpWidget(MaterialApp(
      home: Scaffold(
        body: GatewayCard(status: s, now: () => uploaded.add(sinceUpload)),
      ),
    ));
  }

  testWidgets('live gateway: level, source, forecast and timing', (tester) async {
    await show(tester, status(), const Duration(seconds: 2));
    expect(find.text('Gateway QNX 8.0'), findsOneWidget);
    expect(find.text('AKTIF'), findsOneWidget);
    expect(find.text('KUNING'), findsOneWidget);
    expect(find.text('Diputuskan dari prediksi laju kenaikan air'), findsOneWidget);
    expect(find.text('Naik 4,0 cm/menit · MERAH dalam ±9,9 menit'), findsOneWidget);
    expect(find.text('359 µs'), findsOneWidget);
    expect(find.text('1,34 ms'), findsOneWidget);
    expect(find.text('0 / 1.234'), findsOneWidget);
    expect(find.text('Node 1 · mode GATEWAY · diperbarui 2 dtk lalu'), findsOneWidget);
  });

  testWidgets('no clear rise', (tester) async {
    await show(tester, status(level: 'HIJAU', eta: null), const Duration(seconds: 1));
    expect(find.text('HIJAU'), findsOneWidget);
    expect(find.text('Tidak ada kenaikan air yang jelas'), findsOneWidget);
  });

  testWidgets('stale uploads mean the node runs on its own (FALLBACK)', (tester) async {
    await show(tester, status(), const Duration(minutes: 5));
    expect(find.text('TIDAK AKTIF'), findsOneWidget);
    expect(find.textContaining('mode FALLBACK'), findsOneWidget);
    expect(find.text('Terakhir terlihat 5 menit lalu'), findsOneWidget);
    expect(find.text('KUNING'), findsNothing);
  });

  testWidgets('no gateway object at all', (tester) async {
    await show(tester, null, Duration.zero);
    expect(find.text('Gateway QNX 8.0'), findsOneWidget);
    expect(find.text('TIDAK AKTIF'), findsOneWidget);
    expect(find.textContaining('Terakhir terlihat'), findsNothing);
  });

  testWidgets('the node itself reports FALLBACK', (tester) async {
    await show(tester, status(mode: 'FALLBACK'), const Duration(seconds: 2));
    expect(find.text('TIDAK AKTIF'), findsOneWidget);
  });
}
