import 'dart:async';

import 'package:flutter/material.dart';
import 'package:google_fonts/google_fonts.dart';
import 'package:intl/intl.dart';

import '../models/gateway_status.dart';
import '../services/app_theme.dart';

/// Shows the QNX gateway's latest decision (level, source, forecast) and its
/// timing, or that the node is running on its own thresholds (FALLBACK).
class GatewayCard extends StatefulWidget {
  final GatewayStatus? status;
  final int serverOffsetMs;

  /// Clock for the age of the last upload; tests pass a fixed one.
  final DateTime Function() now;

  const GatewayCard({
    super.key,
    required this.status,
    this.serverOffsetMs = 0,
    this.now = DateTime.now,
  });

  @override
  State<GatewayCard> createState() => _GatewayCardState();
}

class _GatewayCardState extends State<GatewayCard> {
  Timer? _tick;

  @override
  void initState() {
    super.initState();
    // The age label and the live/stale state change with time, not only with new data.
    _tick = Timer.periodic(const Duration(seconds: 1), (_) {
      if (mounted) setState(() {});
    });
  }

  @override
  void dispose() {
    _tick?.cancel();
    super.dispose();
  }

  static Color levelColor(String level) => switch (level) {
        'MERAH' => AppTheme.offline,
        'KUNING' => AppTheme.warning,
        'HIJAU' => AppTheme.online,
        _ => AppTheme.subtext,
      };

  static String ageLabel(Duration a) {
    if (a.inSeconds < 60) return '${a.inSeconds} dtk lalu';
    if (a.inMinutes < 60) return '${a.inMinutes} menit lalu';
    if (a.inHours < 24) return '${a.inHours} jam lalu';
    return '${a.inDays} hari lalu';
  }

  @override
  Widget build(BuildContext context) {
    final s = widget.status;
    final now = widget.now();
    final feed = s?.feed(now, serverOffsetMs: widget.serverOffsetMs) ??
        GatewayFeed.unknown;
    final live = s != null && feed == GatewayFeed.active;
    final age = s?.age(now, serverOffsetMs: widget.serverOffsetMs);
    final accent = live ? levelColor(s.level) : AppTheme.subtext;

    return Container(
      margin: const EdgeInsets.symmetric(horizontal: 16),
      padding: const EdgeInsets.all(16),
      decoration: BoxDecoration(
        color: AppTheme.cardSolid,
        borderRadius: BorderRadius.circular(22),
        border: Border.all(color: accent.withValues(alpha: 0.25)),
        boxShadow: [
          BoxShadow(
            color: accent.withValues(alpha: 0.10),
            blurRadius: 16,
            offset: const Offset(0, 6),
          ),
        ],
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          _header(feed),
          const SizedBox(height: 14),
          if (live)
            ..._liveBody(s, age ?? Duration.zero)
          else
            ..._unconfirmedBody(feed, age),
        ],
      ),
    );
  }

  Widget _header(GatewayFeed feed) {
    final live = feed == GatewayFeed.active;
    final color = live ? AppTheme.online : AppTheme.subtext;
    return Row(
      children: [
        Container(
          padding: const EdgeInsets.all(7),
          decoration: BoxDecoration(
            color: AppTheme.colPres.withValues(alpha: 0.12),
            borderRadius: BorderRadius.circular(10),
          ),
          child: const Icon(Icons.memory_rounded,
              size: 18, color: AppTheme.colPres),
        ),
        const SizedBox(width: 10),
        Expanded(
          child: Text(
            'Gateway ${widget.status?.os ?? 'QNX 8.0'}',
            style: GoogleFonts.outfit(
              color: AppTheme.text,
              fontSize: 14,
              fontWeight: FontWeight.w800,
            ),
          ),
        ),
        Container(
          padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 5),
          decoration: BoxDecoration(
            color: color.withValues(alpha: 0.12),
            borderRadius: BorderRadius.circular(20),
          ),
          child: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              Icon(live ? Icons.circle : Icons.circle_outlined,
                  size: 8, color: color),
              const SizedBox(width: 6),
              Text(
                switch (feed) {
                  GatewayFeed.active => 'AKTIF',
                  GatewayFeed.fallback => 'FALLBACK',
                  GatewayFeed.stale => 'DATA LAMA',
                  GatewayFeed.unknown => 'BELUM DIKETAHUI',
                },
                style: GoogleFonts.outfit(
                  color: color,
                  fontSize: 10,
                  letterSpacing: 0.6,
                  fontWeight: FontWeight.w800,
                ),
              ),
            ],
          ),
        ),
      ],
    );
  }

  List<Widget> _liveBody(GatewayStatus s, Duration age) {
    final color = levelColor(s.level);
    final forecast = s.forecastLabel;
    final count = NumberFormat.decimalPattern('id');
    return [
      Row(
        children: [
          Container(
            padding: const EdgeInsets.symmetric(horizontal: 14, vertical: 8),
            decoration: BoxDecoration(
              color: color,
              borderRadius: BorderRadius.circular(12),
            ),
            child: Text(
              s.level,
              style: GoogleFonts.outfit(
                color: Colors.white,
                fontSize: 16,
                letterSpacing: 1.0,
                fontWeight: FontWeight.w800,
              ),
            ),
          ),
          const SizedBox(width: 12),
          Expanded(
            child: Text(
              'Diputuskan dari ${s.sourceLabel}',
              style: GoogleFonts.outfit(
                  color: AppTheme.text, fontSize: 12, height: 1.3),
            ),
          ),
        ],
      ),
      const SizedBox(height: 10),
      Row(
        children: [
          Icon(
            forecast != null
                ? Icons.trending_up_rounded
                : Icons.trending_flat_rounded,
            size: 16,
            color: forecast != null ? AppTheme.warning : AppTheme.subtext,
          ),
          const SizedBox(width: 6),
          Expanded(
            child: Text(
              s.distanceLost
                  ? 'Prediksi dijeda. Menunggu pembacaan jarak.'
                  : forecast ?? 'Tidak ada kenaikan air yang jelas',
              style: GoogleFonts.outfit(
                color: forecast != null ? AppTheme.text : AppTheme.subtext,
                fontSize: 12,
                fontWeight:
                    forecast != null ? FontWeight.w700 : FontWeight.w500,
              ),
            ),
          ),
        ],
      ),
      const SizedBox(height: 10),
      if (s.sensorFlags == null)
        const Text('Kesehatan sensor belum dilaporkan.')
      else
        Wrap(spacing: 10, runSpacing: 6, children: [
          for (final sensor in StationSensor.values)
            _sensorStatus(
                sensor,
                sensor.valid(s.sensorFlags) == true &&
                    !(sensor == StationSensor.distance && s.distanceLost)),
        ]),
      const SizedBox(height: 14),
      Row(
        children: [
          _metric('Latensi p99', GatewayStatus.formatUs(s.latencyP99Us)),
          _metric('Maksimum', GatewayStatus.formatUs(s.latencyMaxUs)),
          _metric(
            'Lewat tenggat ${s.deadlineUs ~/ 1000} ms',
            '${count.format(s.deadlineMisses)} / ${count.format(s.decisions)}',
            warn: s.deadlineMisses > 0,
          ),
        ],
      ),
      const SizedBox(height: 12),
      Text(
        'Node ${s.nodeId} · mode ${s.nodeMode} · diperbarui ${ageLabel(age)}',
        style: GoogleFonts.outfit(color: AppTheme.subtext, fontSize: 10.5),
      ),
    ];
  }

  Widget _sensorStatus(StationSensor sensor, bool valid) {
    final color = valid ? AppTheme.online : AppTheme.offline;
    return Text('${sensor.label} · ${valid ? "OK" : "tidak tersedia"}',
        style: GoogleFonts.outfit(
            fontSize: 11, fontWeight: FontWeight.w700, color: color));
  }

  List<Widget> _unconfirmedBody(GatewayFeed feed, Duration? age) {
    return [
      Text(
        switch (feed) {
          GatewayFeed.fallback =>
            'Node melaporkan mode FALLBACK dengan ambang batas lokal.',
          GatewayFeed.stale =>
            'Pembaruan cloud terlambat. Mode node saat ini belum diketahui.',
          _ => 'Belum ada laporan mode node yang dapat diverifikasi.',
        },
        style: GoogleFonts.outfit(
            color: AppTheme.text, fontSize: 12, height: 1.35),
      ),
      if (age != null) ...[
        const SizedBox(height: 8),
        Text(
          'Terakhir terlihat ${ageLabel(age)} · ${widget.status!.level} (${widget.status!.sourceLabel})',
          style: GoogleFonts.outfit(color: AppTheme.subtext, fontSize: 10.5),
        ),
      ],
    ];
  }

  Widget _metric(String label, String value, {bool warn = false}) {
    return Expanded(
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Text(
            label,
            style: GoogleFonts.outfit(
                color: AppTheme.subtext,
                fontSize: 10,
                fontWeight: FontWeight.w600),
          ),
          const SizedBox(height: 2),
          Text(
            value,
            style: GoogleFonts.outfit(
              color: warn ? AppTheme.offline : AppTheme.text,
              fontSize: 14,
              fontWeight: FontWeight.w800,
            ),
          ),
        ],
      ),
    );
  }
}
