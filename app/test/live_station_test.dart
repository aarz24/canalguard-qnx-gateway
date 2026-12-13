import 'package:flutter_test/flutter_test.dart';
import 'package:wx_station/models/gateway_status.dart';
import 'package:wx_station/models/live_station.dart';
import 'package:wx_station/models/weather_data.dart';

void main() {
  final now = DateTime.utc(2026, 12, 10);
  test('explicit ESP32 fallback preserves hysteresis and masks lost echo', () {
    final payload = {
      'timestamp': now.millisecondsSinceEpoch,
      'node_mode': 'FALLBACK',
      'node_id': 1,
      'node_level': 'MERAH',
      'sensor_flags': 31,
      'distance': 32.0,
    };
    final d = WeatherData.fromMap(payload);
    expect(d.gateway?.feed(now), GatewayFeed.fallback);
    expect(d.gateway?.levelNum, 2);
    expect(d.alert, CanalLevel.red);
    expect(d.gateway?.feed(now.add(const Duration(seconds: 16))),
        GatewayFeed.stale);
    final missing = WeatherData.fromMap({...payload, 'sensor_flags': 29});
    expect(missing.distanceAvailable, isFalse);
    expect(missing.alert, isNull);
    expect(WeatherData.fromMap({'distance': 32}).gateway, isNull);
  });

  WeatherData reading(
          {double distance = 60,
          String? level,
          int? flags,
          String source = 'threshold',
          String mode = 'GATEWAY',
          CanalLevel? previous}) =>
      WeatherData.fromMap({
        'distance': distance,
        'timestamp': now.millisecondsSinceEpoch,
        if (level != null)
          'gateway': {
            'level': level,
            'source': source,
            'node_mode': mode,
            'updated_at': now.millisecondsSinceEpoch,
            if (flags != null) 'sensor_flags': flags,
          },
      }, previousLevel: previous);

  test('threshold transitions follow QNX inclusive boundaries and hysteresis',
      () {
    CanalLevel? level;
    for (final (distance, expected) in [
      (85.0, CanalLevel.green),
      (50.0, CanalLevel.yellow),
      (30.0, CanalLevel.red),
      (33.0, CanalLevel.red),
      (double.nan, CanalLevel.red),
      (-1.0, CanalLevel.red),
      (33.1, CanalLevel.yellow),
      (53.0, CanalLevel.yellow),
      (53.1, CanalLevel.green),
    ]) {
      level = CanalLevel.next(distance, level);
      expect(level, expected, reason: 'distance $distance');
    }
    expect(reading(distance: 25).distanceLabel, 'MERAH');
    expect(reading(distance: -1).alert, isNull);
  });

  test('predictive yellow never changes local threshold memory', () {
    final prediction =
        reading(distance: 52, level: 'KUNING', source: 'predictive');
    expect(prediction.alert, CanalLevel.yellow);
    expect(prediction.localLevel, CanalLevel.green);
    expect(reading(distance: 52, previous: prediction.localLevel).alert,
        CanalLevel.green);
    expect(reading(distance: 52, level: 'KUNING', mode: 'FALLBACK').alert,
        CanalLevel.green);
  });

  test('health flags and missing sensor observations survive cache round trip',
      () {
    final d = reading(level: 'MERAH', flags: 28, source: 'sensor-lost');
    expect(d.alert, isNull);
    expect(d.dhtAvailable, isFalse);
    expect(d.lightAvailable, isTrue);
    expect(d.offline.distanceAvailable, isFalse);
    expect(d.offline.dhtAvailable, isFalse);
    expect(d.offline.gateway, isNull);
    expect(
        StationSensor.dht.valid(reading(level: 'HIJAU').sensorFlags), isNull);
  });

  test('AI cannot race green-red-green, validity changes, or stale expiry', () {
    final station = LiveStation();
    station.accept(reading(level: 'HIJAU', flags: 31), now);
    final firstRequest = station.revision;
    station.accept(reading(level: 'HIJAU', flags: 31, distance: 62), now);
    expect(station.canUseAdvice(firstRequest, now), isTrue);
    station.accept(reading(level: 'MERAH', flags: 31, distance: 29), now);
    station.accept(reading(level: 'HIJAU', flags: 31), now);
    expect(station.canUseAdvice(firstRequest, now), isFalse);
    final beforeSensorLoss = station.revision;
    station.accept(reading(level: 'HIJAU', flags: 30), now);
    expect(station.canUseAdvice(beforeSensorLoss, now), isFalse);
    final current = station.revision;
    final later = now.add(const Duration(seconds: 16));
    expect(station.canUseAdvice(current, later), isFalse);
    expect(station.refresh(later), isTrue);
    expect(station.reading.alert, isNull);
    expect(station.gateway!.feed(later), GatewayFeed.stale);
    station.serverOffsetMs = -16000;
    expect(station.refresh(later), isTrue);
    expect(station.reading.alert, CanalLevel.green);
    expect(station.canUseAdvice(current, later), isFalse);
  });
}
