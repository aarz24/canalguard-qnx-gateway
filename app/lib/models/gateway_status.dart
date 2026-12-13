// ─── GatewayStatus ──────────────────────────────────────────
// The QNX gateway's latest decision and timing. Its cg-cloud process
// uploads them under weather_station/gateway every 3 s while the sensor
// node is talking to the gateway (repo: canalguard-qnx-gateway).
// When the gateway is out of the loop the node uploads by itself and the
// "gateway" object disappears, or stops updating.
enum GatewayFeed { active, fallback, stale, unknown }

/// The sensor bit assignments in proto/canalguard_proto.h.
enum StationSensor {
  dht(1, 'DHT22'),
  distance(2, 'Ultrasonik'),
  light(4, 'Cahaya'),
  wind(8, 'Angin'),
  ads(16, 'ADS1115');

  final int mask;
  final String label;
  const StationSensor(this.mask, this.label);

  // Old firmware did not report flags. Treat those readings as unverified.
  bool? valid(int? flags) => flags == null ? null : flags & mask != 0;
}

class GatewayStatus {
  /// Stale cloud telemetry alone cannot establish that the gateway failed.
  static const staleAfter = Duration(seconds: 15);

  final String os;
  final int nodeId;
  final String level; // HIJAU, KUNING, MERAH
  final int levelNum; // 0, 1, 2
  final String source; // threshold, predictive, sensor-lost
  final double riseCmMin;
  final double? etaMerahS; // null until the water clearly rises
  final String nodeMode; // GATEWAY or FALLBACK, as the node reported
  final int? sensorFlags;
  final int nodeSeq;
  final int decisions;
  final int deadlineMisses;
  final int deadlineUs;
  final int latencyP99Us;
  final int latencyMaxUs;
  final int uptimeS;
  final DateTime? updatedAt; // Firebase server time of the upload

  const GatewayStatus({
    required this.os,
    required this.nodeId,
    required this.level,
    required this.levelNum,
    required this.source,
    required this.riseCmMin,
    required this.etaMerahS,
    required this.nodeMode,
    this.sensorFlags,
    required this.nodeSeq,
    required this.decisions,
    required this.deadlineMisses,
    required this.deadlineUs,
    required this.latencyP99Us,
    required this.latencyMaxUs,
    required this.uptimeS,
    required this.updatedAt,
  });

  /// Parses weather_station/gateway. Returns null when it is missing or has
  /// no level (not written by the gateway).
  static GatewayStatus? fromMap(Object? value) {
    if (value is! Map) return null;
    final level = value['level'];
    if (level is! String ||
        !const ['HIJAU', 'KUNING', 'MERAH'].contains(level)) {
      return null;
    }
    final flags = value['sensor_flags'];
    final updated = _int(value['updated_at']);
    final eta = value['eta_merah_s'];
    return GatewayStatus(
      os: _str(value['os'], 'QNX'),
      nodeId: _int(value['node_id']),
      level: level,
      levelNum: _int(value['level_num']),
      source: _str(value['source'], 'threshold'),
      riseCmMin: _double(value['rise_cm_min']),
      etaMerahS: eta is num && eta >= 0 ? eta.toDouble() : null,
      nodeMode: _str(value['node_mode'], '?'),
      sensorFlags: flags is int && flags >= 0 ? flags : null,
      nodeSeq: _int(value['node_seq']),
      decisions: _int(value['decisions']),
      deadlineMisses: _int(value['deadline_misses']),
      deadlineUs: _int(value['deadline_us']),
      latencyP99Us: _int(value['latency_p99_us']),
      latencyMaxUs: _int(value['latency_max_us']),
      uptimeS: _int(value['uptime_s']),
      updatedAt:
          updated > 0 ? DateTime.fromMillisecondsSinceEpoch(updated) : null,
    );
  }

  /// Time since the last upload, given the Firebase server clock's offset
  /// from this device's clock (.info/serverTimeOffset).
  Duration? age(DateTime deviceNow, {int serverOffsetMs = 0}) {
    final t = updatedAt;
    if (t == null) return null;
    final serverNow = deviceNow.add(Duration(milliseconds: serverOffsetMs));
    final a = serverNow.difference(t);
    if (a < -staleAfter) return null;
    return a.isNegative ? Duration.zero : a;
  }

  GatewayFeed feed(DateTime deviceNow, {int serverOffsetMs = 0}) {
    final a = age(deviceNow, serverOffsetMs: serverOffsetMs);
    if (a == null) return GatewayFeed.unknown;
    if (a > staleAfter) return GatewayFeed.stale;
    return switch (nodeMode) {
      'GATEWAY' => GatewayFeed.active,
      'FALLBACK' => GatewayFeed.fallback,
      _ => GatewayFeed.unknown,
    };
  }

  bool isLive(DateTime deviceNow, {int serverOffsetMs = 0}) =>
      feed(deviceNow, serverOffsetMs: serverOffsetMs) == GatewayFeed.active;

  bool get distanceLost =>
      source == 'sensor-lost' ||
      StationSensor.distance.valid(sensorFlags) == false;

  /// Source of the decision, in Indonesian for the dashboard.
  String get sourceLabel => switch (source) {
        'threshold' => 'ambang batas jarak air',
        'predictive' => 'prediksi laju kenaikan air',
        'sensor-lost' => 'sensor jarak hilang, level ditahan',
        _ => source,
      };

  /// "Naik 4,0 cm/menit · MERAH dalam ±9,9 menit", or null without a clear rise.
  String? get forecastLabel {
    final eta = etaMerahS;
    if (eta == null || distanceLost) return null;
    final rise = riseCmMin.toStringAsFixed(1).replaceAll('.', ',');
    if (eta <= 0) return 'Naik $rise cm/menit · sudah di level MERAH';
    final mins = (eta / 60).toStringAsFixed(1).replaceAll('.', ',');
    return 'Naik $rise cm/menit · MERAH dalam ±$mins menit';
  }

  // ── AI advises, QNX decides ─────────────────────────────────
  static const _aiRisks = ['RENDAH', 'SEDANG', 'TINGGI', 'KRITIS'];

  /// Lowest Gemini flood risk that agrees with this decision: the AI may warn
  /// more than the gateway, never less.
  String get minimumAiRisk => switch (level) {
        'MERAH' => 'TINGGI',
        'KUNING' => 'SEDANG',
        _ => 'RENDAH',
      };

  /// [risk] raised to [minimumAiRisk] when it is lower; other values unchanged.
  String raiseAiRisk(String risk) {
    final have = _aiRisks.indexOf(risk);
    if (have < 0 || have >= _aiRisks.indexOf(minimumAiRisk)) return risk;
    return minimumAiRisk;
  }

  /// The decision as prompt lines for Gemini (Indonesian, like the rest of the prompt).
  String get aiContext =>
      '- Level peringatan: $level (diputuskan dari $sourceLabel)\n'
      '- ${forecastLabel ?? 'Tidak ada kenaikan air yang jelas'}\n'
      '- Latensi keputusan p99 ${formatUs(latencyP99Us)}; $deadlineMisses dari $decisions '
      'keputusan melewati tenggat ${deadlineUs ~/ 1000} ms\n';

  /// Microseconds as "350 µs" below 1 ms, else as "1,34 ms".
  static String formatUs(int us) {
    if (us < 1000) return '$us µs';
    return '${(us / 1000).toStringAsFixed(2).replaceAll('.', ',')} ms';
  }

  static int _int(Object? v) => v is num ? v.toInt() : 0;
  static double _double(Object? v) => v is num ? v.toDouble() : 0.0;
  static String _str(Object? v, String fallback) =>
      v is String && v.isNotEmpty ? v : fallback;
}
