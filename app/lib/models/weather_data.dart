import 'gateway_status.dart';

/// Same distance thresholds and release margin as cg_threshold_level().
enum CanalLevel {
  green('HIJAU', 'RENDAH'),
  yellow('KUNING', 'SEDANG'),
  red('MERAH', 'TINGGI');

  final String label;
  final String risk;
  const CanalLevel(this.label, this.risk);
  static const redCm = 30.0;
  static const yellowCm = 50.0;
  static const marginCm = 3.0;

  static CanalLevel? next(double distance, [CanalLevel? previous]) {
    if (!(distance > 0 && distance <= 1000)) return previous;
    if (distance <= redCm ||
        (previous == red && distance <= redCm + marginCm)) {
      return red;
    }
    if (distance <= yellowCm ||
        (previous != null &&
            previous != green &&
            distance <= yellowCm + marginCm)) {
      return yellow;
    }
    return green;
  }
}

// ─── WeatherData ────────────────────────────────────────────
// Mirrors the ESP32 DataPacket struct:
//   float temp, hum, pres, wind
class WeatherData {
  final double temp;
  final double hum;
  final double pres;
  final double wind;
  final double light;
  final double rain;
  final double distance;
  final double battery;
  final DateTime timestamp;
  final bool isOnline;
  final GatewayStatus? gateway;
  final int? sensorFlags;
  final CanalLevel? previousLevel;

  const WeatherData({
    required this.temp,
    required this.hum,
    required this.pres,
    required this.wind,
    required this.light,
    required this.rain,
    required this.distance,
    required this.battery,
    required this.timestamp,
    this.isOnline = true,
    this.gateway,
    this.sensorFlags,
    this.previousLevel,
  });

  factory WeatherData.empty() => WeatherData(
      temp: 0,
      hum: 0,
      pres: 0,
      wind: 0,
      light: 0,
      rain: 0,
      distance: 0,
      battery: 0,
      timestamp: DateTime.now(),
      isOnline: false);

  factory WeatherData.fromMap(Map<dynamic, dynamic> m,
      {CanalLevel? previousLevel}) {
    // Only an explicit local-mode report can establish fallback. The board
    // uploads a root measurement without QNX timing counters in this mode.
    final local = m['gateway'] == null && m['node_mode'] == 'FALLBACK';
    final gateway = GatewayStatus.fromMap(local
        ? {
            'os': 'ESP32',
            'node_id': m['node_id'],
            'node_mode': 'FALLBACK',
            'level': m['node_level'],
            'level_num': CanalLevel.values
                .indexWhere((level) => level.label == m['node_level']),
            'sensor_flags': m['sensor_flags'],
            'updated_at': m['timestamp'],
          }
        : m['gateway']);
    return WeatherData(
      gateway: gateway,
      sensorFlags: gateway?.sensorFlags ??
          (m['sensor_flags'] is int ? m['sensor_flags'] : null),
      previousLevel: previousLevel,
      temp: (m['temp'] ?? 0).toDouble(),
      hum: (m['hum'] ?? 0).toDouble(),
      pres: (m['pres'] ?? 0).toDouble(),
      wind: (m['wind'] ?? 0).toDouble(),
      light: (m['light'] ?? 0).toDouble(),
      rain: (m['rain'] ?? 0).toDouble(),
      distance: (m['distance'] ?? 0).toDouble(),
      battery: (m['battery'] ?? 0).toDouble(),
      timestamp: m['timestamp'] != null
          ? DateTime.fromMillisecondsSinceEpoch((m['timestamp'] as num).toInt())
          : gateway?.updatedAt ?? DateTime.fromMillisecondsSinceEpoch(0),
      isOnline: m['isOnline'] ?? true,
    );
  }

  Map<String, dynamic> toMap() => {
        'temp': temp,
        'hum': hum,
        'pres': pres,
        'wind': wind,
        'light': light,
        'rain': rain,
        'distance': distance,
        'battery': battery,
        'timestamp': timestamp.millisecondsSinceEpoch,
        'isOnline': isOnline,
        if (sensorFlags != null) 'sensor_flags': sensorFlags,
      };

  bool get dhtAvailable => StationSensor.dht.valid(sensorFlags) != false;
  bool get windAvailable => StationSensor.wind.valid(sensorFlags) != false;
  bool get lightAvailable => StationSensor.light.valid(sensorFlags) != false;
  bool get adsAvailable => StationSensor.ads.valid(sensorFlags) != false;
  bool get distanceAvailable =>
      distance > 0 &&
      distance <= 1000 &&
      gateway?.distanceLost != true &&
      StationSensor.distance.valid(sensorFlags) != false;

  CanalLevel? get localLevel => distanceAvailable
      ? CanalLevel.next(distance, previousLevel)
      : previousLevel;

  /// The root snapshot contains both the reading and its corresponding QNX
  /// decision. A predictive yellow must never affect local hysteresis.
  CanalLevel? get alert {
    if (!isOnline || !distanceAvailable) return null;
    final g = gateway;
    if (g != null && g.nodeMode == 'FALLBACK' && g.os == 'ESP32') {
      return CanalLevel.values.firstWhere((level) => level.label == g.level);
    }
    if (g != null && g.nodeMode == 'GATEWAY') {
      final qnx = CanalLevel.values.firstWhere((l) => l.label == g.level);
      final local = localLevel!;
      return local.index > qnx.index ? local : qnx;
    }
    return localLevel;
  }

  // Keep only last-known measurements in the cache, never a live gateway claim.
  WeatherData get offline =>
      WeatherData.fromMap({...toMap(), 'isOnline': false});

  bool isFresh(DateTime serverNow) {
    final age = serverNow.difference(timestamp);
    return isOnline &&
        age >= -GatewayStatus.staleAfter &&
        age <= GatewayStatus.staleAfter &&
        (gateway == null ||
            gateway!.feed(serverNow) == GatewayFeed.active ||
            gateway!.feed(serverNow) == GatewayFeed.fallback);
  }

  // ── Labels (exact logic from ESP32 .ino) ──
  String get tempLabel {
    if (temp < 0) return 'FREEZING';
    if (temp < 10) return 'COLD';
    if (temp < 18) return 'COOL';
    if (temp < 24) return 'MILD';
    if (temp < 30) return 'WARM';
    return 'HOT';
  }

  String get humLabel {
    if (hum < 30) return 'DRY';
    if (hum < 50) return 'COMFORT';
    if (hum < 70) return 'MODERATE';
    return 'HUMID';
  }

  String get presLabel {
    if (pres > 1020) return 'HIGH-P';
    if (pres >= 1000) return 'NORMAL';
    return 'LOW-P';
  }

  String get windLabel {
    if (wind < 0.5) return 'CALM';
    if (wind < 1.5) return 'LIGHT';
    if (wind < 3.4) return 'BREEZE';
    if (wind < 5.5) return 'GENTLE';
    if (wind < 8.0) return 'MODERATE';
    if (wind < 10.8) return 'FRESH';
    return 'STRONG';
  }

  String get lightLabel {
    if (light < 200) return 'DARK';
    if (light < 2000) return 'OVERCAST';
    if (light < 10000) return 'CLOUDY';
    if (light < 40000) return 'BRIGHT';
    return 'SUNNY';
  }

  String get rainLabel {
    if (rain == 0) return 'NO RAIN';
    if (rain < 1.0) return 'LIGHT';
    if (rain < 5.0) return 'MODERATE';
    if (rain < 15.0) return 'HEAVY';
    return 'EXTREME';
  }

  /// Convert raw sensor distance to water level (cm) for a given canal depth.
  /// waterLevel = canalDepthCm − distance.
  double waterLevelForDepth(double canalDepthCm) =>
      distance > 0 ? (canalDepthCm - distance).clamp(0.0, canalDepthCm) : 0.0;

  /// Default water level assuming a 100 cm canal sensor height.
  double get waterLevel => waterLevelForDepth(100.0);

  String get distanceLabel =>
      alert?.label ?? (isOnline ? 'SENSOR ?' : 'OFFLINE');

  String get batteryLabel {
    if (battery < 9.0) return 'DEPLETED';
    if (battery < 10.5) return 'LOW';
    if (battery < 11.5) return 'GOOD';
    return 'FULL';
  }

  String get tempEmoji {
    if (temp < 0) return '🥶';
    if (temp < 10) return '❄️';
    if (temp < 18) return '🌤';
    if (temp < 24) return '☀️';
    if (temp < 30) return '🌡';
    return '🔥';
  }

  // Apparent "feels like" temp (Steadman formula simplified)
  double get feelsLike {
    if (temp >= 27 && hum >= 40) {
      // Heat index
      return -8.78469475556 +
          1.61139411 * temp +
          2.33854883889 * hum -
          0.14611605 * temp * hum -
          0.012308094 * temp * temp -
          0.0164248277778 * hum * hum +
          0.002211732 * temp * temp * hum +
          0.00072546 * temp * hum * hum -
          0.000003582 * temp * temp * hum * hum;
    }
    // Wind chill
    if (temp <= 10 && wind > 1.3) {
      return 13.12 +
          0.6215 * temp -
          11.37 * _pow(wind * 3.6, 0.16) +
          0.3965 * temp * _pow(wind * 3.6, 0.16);
    }
    return temp;
  }

  double _pow(double base, double exp) {
    // ignore: unused_local_variable
    double result = 1.0;
    // Simple approximation for small exponents
    return base == 0 ? 0 : _expApprox(exp * _lnApprox(base));
  }

  double _lnApprox(double x) {
    if (x <= 0) return -100;
    double result = 0;
    double y = (x - 1) / (x + 1);
    double y2 = y * y;
    double term = y;
    for (int i = 0; i < 10; i++) {
      result += term / (2 * i + 1);
      term *= y2;
    }
    return 2 * result;
  }

  double _expApprox(double x) {
    double result = 1;
    double term = 1;
    for (int i = 1; i <= 12; i++) {
      term *= x / i;
      result += term;
    }
    return result;
  }

  // Air Quality index (based on humidity+temp heuristic)
  String get airQualityLabel {
    if (hum > 85 && temp > 25) return 'POOR';
    if (hum > 70 || temp > 35) return 'MODERATE';
    if (hum < 20) return 'DRY-AIR';
    return 'GOOD';
  }

  // Weather condition summary
  String get condition {
    if (pres < 990) return 'STORMY';
    if (pres < 1005 && hum > 80) return 'RAINY';
    if (pres < 1005) return 'CLOUDY';
    if (hum < 30) return 'CLEAR & DRY';
    if (temp > 30 && hum > 60) return 'HOT & HUMID';
    return 'FAIR';
  }
}

// ─── Internet weather from Open-Meteo ───────────────────────
class InternetWeather {
  final double temp;
  final double hum;
  final double windSpeed;
  final double pressure;
  final int weatherCode;
  final String location;
  final DateTime fetchedAt;

  const InternetWeather({
    required this.temp,
    required this.hum,
    required this.windSpeed,
    required this.pressure,
    required this.weatherCode,
    required this.location,
    required this.fetchedAt,
  });

  String get conditionLabel {
    if (weatherCode == 0) return 'CLEAR SKY';
    if (weatherCode <= 3) return 'PARTLY CLOUDY';
    if (weatherCode <= 49) return 'FOGGY';
    if (weatherCode <= 69) return 'DRIZZLE';
    if (weatherCode <= 79) return 'SNOW';
    if (weatherCode <= 99) return 'THUNDERSTORM';
    return 'UNKNOWN';
  }

  String get conditionEmoji {
    if (weatherCode == 0) return '☀️';
    if (weatherCode <= 3) return '⛅';
    if (weatherCode <= 49) return '🌫';
    if (weatherCode <= 69) return '🌧';
    if (weatherCode <= 79) return '❄️';
    if (weatherCode <= 99) return '⛈';
    return '🌡';
  }
}
