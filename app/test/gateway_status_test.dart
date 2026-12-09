import 'package:flutter_test/flutter_test.dart';
import 'package:wx_station/models/gateway_status.dart';

// A weather_station/gateway object as cg-cloud uploads it (Firebase returns
// ints for whole numbers and doubles otherwise).
Map<String, Object?> upload({
  String level = 'KUNING',
  String source = 'predictive',
  Object? eta = 594,
  String mode = 'GATEWAY',
  int updatedAt = 1796846912052,
}) =>
    {
      'os': 'QNX 8.0',
      'node_id': 1,
      'level': level,
      'level_num': level == 'MERAH' ? 2 : (level == 'KUNING' ? 1 : 0),
      'source': source,
      'rise_cm_min': 4.0,
      'eta_merah_s': eta,
      'node_mode': mode,
      'node_seq': 1732,
      'decisions': 209,
      'deadline_misses': 0,
      'deadline_us': 10000,
      'latency_p99_us': 1019,
      'latency_max_us': 2035,
      'uptime_s': 718,
      'updated_at': updatedAt,
    };

void main() {
  final uploaded = DateTime.fromMillisecondsSinceEpoch(1796846912052);

  test('parses an upload from cg-cloud', () {
    final g = GatewayStatus.fromMap(upload())!;
    expect(g.os, 'QNX 8.0');
    expect(g.nodeId, 1);
    expect(g.level, 'KUNING');
    expect(g.levelNum, 1);
    expect(g.source, 'predictive');
    expect(g.riseCmMin, 4.0);
    expect(g.etaMerahS, 594.0);
    expect(g.nodeMode, 'GATEWAY');
    expect(g.nodeSeq, 1732);
    expect(g.decisions, 209);
    expect(g.deadlineMisses, 0);
    expect(g.deadlineUs, 10000);
    expect(g.latencyP99Us, 1019);
    expect(g.latencyMaxUs, 2035);
    expect(g.uptimeS, 718);
    expect(g.updatedAt, uploaded);
  });

  test('missing or foreign objects give null', () {
    expect(GatewayStatus.fromMap(null), isNull);
    expect(GatewayStatus.fromMap('text'), isNull);
    expect(GatewayStatus.fromMap(<String, Object?>{}), isNull);
    expect(GatewayStatus.fromMap({'level': ''}), isNull);
    expect(GatewayStatus.fromMap({'level': 2}), isNull);
  });

  test('odd field types fall back instead of throwing', () {
    final g = GatewayStatus.fromMap({
      'level': 'HIJAU',
      'node_id': '1',
      'rise_cm_min': null,
      'latency_p99_us': 350.7,
      'updated_at': 'soon',
    })!;
    expect(g.nodeId, 0);
    expect(g.riseCmMin, 0.0);
    expect(g.latencyP99Us, 350);
    expect(g.updatedAt, isNull);
    expect(g.os, 'QNX');
    expect(g.nodeMode, '?');
  });

  test('no clear rise: eta is null and there is no forecast label', () {
    expect(GatewayStatus.fromMap(upload(eta: null))!.etaMerahS, isNull);
    expect(GatewayStatus.fromMap(upload(eta: -1))!.etaMerahS, isNull);
    expect(GatewayStatus.fromMap(upload(eta: null))!.forecastLabel, isNull);
  });

  test('forecast label uses Indonesian decimals', () {
    expect(GatewayStatus.fromMap(upload(eta: 594))!.forecastLabel, 'Naik 4,0 cm/menit · MERAH dalam ±9,9 menit');
    expect(GatewayStatus.fromMap(upload(eta: 0))!.forecastLabel, 'Naik 4,0 cm/menit · sudah di level MERAH');
  });

  test('live only while uploads are fresh on the server clock and the node follows the gateway', () {
    final g = GatewayStatus.fromMap(upload())!;
    final at = uploaded.add(const Duration(seconds: 4));
    expect(g.age(at), const Duration(seconds: 4));
    expect(g.isLive(at), isTrue);
    expect(g.isLive(uploaded.add(const Duration(seconds: 16))), isFalse);
    // This device's clock runs 20 s behind the server: 4 s on the device is 24 s on the server.
    expect(g.isLive(at, serverOffsetMs: 20000), isFalse);
    // ...and 20 s ahead: an upload 16 s ago by the device clock is 0 s ago on the server.
    expect(g.isLive(uploaded.add(const Duration(seconds: 16)), serverOffsetMs: -16000), isTrue);
    // A clock slightly behind the upload time doesn't give a negative age.
    expect(g.age(uploaded.subtract(const Duration(seconds: 2))), Duration.zero);
    expect(GatewayStatus.fromMap(upload(mode: 'FALLBACK'))!.isLive(at), isFalse);
    expect(GatewayStatus.fromMap({'level': 'HIJAU'})!.isLive(at), isFalse);
  });

  test('AI risk is never below the gateway decision', () {
    final hijau = GatewayStatus.fromMap(upload(level: 'HIJAU'))!;
    final kuning = GatewayStatus.fromMap(upload(level: 'KUNING'))!;
    final merah = GatewayStatus.fromMap(upload(level: 'MERAH'))!;
    expect(hijau.raiseAiRisk('RENDAH'), 'RENDAH');
    expect(kuning.raiseAiRisk('RENDAH'), 'SEDANG');
    expect(kuning.raiseAiRisk('TINGGI'), 'TINGGI');
    expect(merah.raiseAiRisk('RENDAH'), 'TINGGI');
    expect(merah.raiseAiRisk('SEDANG'), 'TINGGI');
    expect(merah.raiseAiRisk('KRITIS'), 'KRITIS');
    expect(merah.raiseAiRisk('COOLDOWN'), 'COOLDOWN');
    expect(merah.raiseAiRisk('UNKNOWN'), 'UNKNOWN');
  });

  test('prompt context names the decision, the forecast and the timing', () {
    final ctx = GatewayStatus.fromMap(upload())!.aiContext;
    expect(ctx, contains('Level peringatan: KUNING (diputuskan dari prediksi laju kenaikan air)'));
    expect(ctx, contains('Naik 4,0 cm/menit · MERAH dalam ±9,9 menit'));
    expect(ctx, contains('Latensi keputusan p99 1,02 ms; 0 dari 209 keputusan melewati tenggat 10 ms'));
    expect(GatewayStatus.fromMap(upload(eta: null))!.aiContext, contains('Tidak ada kenaikan air yang jelas'));
  });

  test('source labels and latency formatting', () {
    expect(GatewayStatus.fromMap(upload(source: 'threshold'))!.sourceLabel, 'ambang batas jarak air');
    expect(GatewayStatus.fromMap(upload(source: 'predictive'))!.sourceLabel, 'prediksi laju kenaikan air');
    expect(GatewayStatus.fromMap(upload(source: 'sensor-lost'))!.sourceLabel, 'sensor jarak hilang, level ditahan');
    expect(GatewayStatus.formatUs(359), '359 µs');
    expect(GatewayStatus.formatUs(1336), '1,34 ms');
  });
}
