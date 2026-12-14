/*
  ══════════════════════════════════════════════════════════════════════
  CanalGuard Monitor — Sensor Node v2 (ESP32, PlatformIO)
  Talks to the CanalGuard QNX 8.0 gateway over UDP.
  ══════════════════════════════════════════════════════════════════════

  Hardware (unchanged from v1):
    - ESP32 DevKit v1
    - RS485 Modbus Ambient Light Sensor (Addr 0x01, Reg 0x0002-0x0003)
    - RS485 Modbus Wind Speed Sensor   (Addr 0x02, Reg 0x0000)
    - MAX485 TTL-to-RS485 Transceiver  (DE/RE tied → GPIO 27)
    - DHT22 Temperature & Humidity     (GPIO 13)
    - Rain Gauge (tipping bucket)      (GPIO 14, interrupt on FALLING)
    - JSN-SR04T Ultrasonic Distance    (Trig GPIO 5, Echo GPIO 18)
    - ADS1115 ADC for Battery Voltage  (I2C, Channel A0, voltage divider)

  What's new in v2 (each 3 s sensor cycle):
    1. Compute the node's own alert level (same thresholds as v1). This is
       the safety floor: the display never shows less than this.
    2. Send a cg_telemetry_t packet (proto/canalguard_proto.h) to the QNX
       gateway on UDP port 5005.
    3. Wait up to 300 ms for the gateway's cg_command_t reply, sending the
       same packet once more if there is no reply after 150 ms.
    4. Show the higher of the gateway's level and the node's own level on
       the 3-color display, through the same ESP-NOW AlertPacket as v1
       (the actuator firmware is unchanged).
    If the gateway hasn't answered for 10 s the node reports FALLBACK mode
    and uses only its own level, exactly like v1.

  Firebase: while the gateway answers, its cg-cloud process uploads the
  readings. In FALLBACK a dedicated worker uploads the newest snapshot.
  Neither path waits on HTTPS in the normal sensor loop.

  WiFi reconnects in the background; the node keeps measuring and alerting
  on its own thresholds meanwhile.

  Demo build (env esp32dev_slowcloud, for "before" footage only):
  CG_DEMO_V1_SLOW_CLOUD_MS makes the node behave like v1 (no gateway, alerts
  and uploads in one loop) and makes every Firebase request block that many
  ms first, like a request that runs into its timeout.
  ══════════════════════════════════════════════════════════════════════
*/

#include <Arduino.h>
#include <ModbusMaster.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include "DHT.h"
#include <Adafruit_ADS1X15.h>
#include <esp_now.h>
#include <esp_wifi.h>
#ifndef CG_DEMO_V1_SLOW_CLOUD_MS
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include "fallback_policy.h"
#endif

#include "canalguard_proto.h"
#include "secrets.h"

// ═══════════════════════════════════════════════════════════════════
//  PIN DEFINITIONS
// ═══════════════════════════════════════════════════════════════════
#define RS485_RX   16
#define RS485_TX   17
#define RS485_RTS  27
#define DHTPIN     13
#define RAIN_PIN   14
#define TRIG_PIN   5
#define ECHO_PIN   18

// ═══════════════════════════════════════════════════════════════════
//  SENSOR CONFIGURATIONS
// ═══════════════════════════════════════════════════════════════════
#define LIGHT_SENSOR_ADDR  0x01
#define WIND_SENSOR_ADDR   0x02
#define LIGHT_REG_START    0x0002
#define BAUD_RATE          9600
#define DHTTYPE            DHT22

// ═══════════════════════════════════════════════════════════════════
//  TIMING
// ═══════════════════════════════════════════════════════════════════
const unsigned long SENSOR_READ_INTERVAL    = 3000;
#ifdef CG_DEMO_V1_SLOW_CLOUD_MS
const unsigned long LIVE_UPLOAD_INTERVAL    = 3000;
#endif
const unsigned long HISTORY_UPLOAD_INTERVAL = 60000;
const unsigned long WIFI_RETRY_INTERVAL     = 30000;
const unsigned long ULTRASONIC_TIMEOUT_US   = 35000;
const unsigned long PING_INTERVAL_US        = 60000;
const unsigned long GATEWAY_REPLY_TIMEOUT   = 300;    // ms to wait for the command, in total
const unsigned long GATEWAY_RESEND_MS       = 150;    // no reply by then: send the packet once more
const unsigned long GATEWAY_SILENCE_MS      = 10000;  // no reply this long → FALLBACK

#ifdef CG_DEMO_V1_SLOW_CLOUD_MS
static const bool DEMO_V1 = true;    // "before" demo build: see the header comment
#else
static const bool DEMO_V1 = false;
#endif

// ═══════════════════════════════════════════════════════════════════
//  INSTANCES
// ═══════════════════════════════════════════════════════════════════
ModbusMaster     node;
DHT              dht(DHTPIN, DHTTYPE);
#ifdef CG_DEMO_V1_SLOW_CLOUD_MS
WiFiClientSecure wifiClient;
#else
static FallbackPolicy uploadPolicy;
#endif
Adafruit_ADS1115 ads;
WiFiUDP          udp;
IPAddress        gatewayIP;
bool             gatewayIPValid = false;

// ═══════════════════════════════════════════════════════════════════
//  RAIN GAUGE
// ═══════════════════════════════════════════════════════════════════
static const float   MM_PER_TIP       = 0.70f;
static volatile long tipCount         = 0;
static volatile float totalRainMM     = 0.0f;
static volatile unsigned long lastTipMs = 0;
static const unsigned long TIP_DEBOUNCE_MS = 200;

// ═══════════════════════════════════════════════════════════════════
//  STATE
// ═══════════════════════════════════════════════════════════════════
static unsigned long lastSensorReadMs    = 0;
#ifdef CG_DEMO_V1_SLOW_CLOUD_MS
static unsigned long lastLiveUploadMs    = 0;
static unsigned long lastHistoryUploadMs = 0;
static bool          firstHistoryDone    = false;
#endif
static unsigned long lastWiFiRetryMs     = 0;

static float lastGoodTemp = 27.0f, lastGoodHum = 70.0f, lastGoodLux = 0.0f;
static float lastGoodWind = 0.0f, lastGoodDistance = 120.0f, lastGoodBattery = 12.6f;
static bool  distanceSeeded = false;   // smoothing starts from the first real echo

static float curTemp = 27.0f, curHum = 70.0f, curLux = 0.0f, curWind = 0.0f;
static float curRainMM = 0.0f, curDistance = 120.0f, curBattery = 12.6f;

static bool dhtOK = false, lightOK = false, windOK = false;
static bool ultrasonicOK = false, adsOK = false, wifiOK = false;

// ═══════════════════════════════════════════════════════════════════
//  ALERT LEVELS
// ═══════════════════════════════════════════════════════════════════
#define CANALGUARD_MAGIC    0x50464C44UL   // ESP-NOW packet to the actuator (unchanged)
#define ALERT_RED_CM        30.0f
#define ALERT_YELLOW_CM     50.0f
#define ALERT_HYSTERESIS_CM 3.0f
#define SENSOR_HEIGHT_CM    100.0f

uint8_t actuatorMAC[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

typedef struct __attribute__((packed)) {
  uint32_t magic;
  uint8_t  alertLevel;
  float    distanceCm;
  float    waterLevelCm;
  uint32_t seq;
} AlertPacket;

static bool     espNowOK      = false;
static uint32_t espNowSeq     = 0;
static uint8_t  ownLevel      = CG_LEVEL_HIJAU;  // from this node's thresholds
static uint8_t  shownLevel    = CG_LEVEL_HIJAU;  // what the display shows

// Gateway link
static uint32_t      telemetrySeq    = 0;
static uint16_t      lastRttMs       = CG_RTT_NONE;
static unsigned long lastGatewayOkMs = 0;
static bool          gatewayEverOk   = false;
static uint8_t       gatewayLevel    = CG_LEVEL_HIJAU;
static uint8_t       gatewaySource   = CG_SRC_THRESHOLD;
static uint32_t      gwReplies = 0, gwTimeouts = 0, gwBad = 0;

static const char* LEVEL_NAMES[] = {"HIJAU", "KUNING", "MERAH"};
static const char* SOURCE_NAMES[] = {"threshold", "predictive", "sensor-lost"};

// ═══════════════════════════════════════════════════════════════════
//  RS485 / RAIN ISR / MODBUS HELPERS (unchanged from v1)
// ═══════════════════════════════════════════════════════════════════
void preTransmission() {
  digitalWrite(RS485_RTS, HIGH);
  delayMicroseconds(80);
}

void postTransmission() {
  Serial2.flush();
  delayMicroseconds(200);
  digitalWrite(RS485_RTS, LOW);
}

void IRAM_ATTR onRainTip() {
  unsigned long now = millis();
  if (now - lastTipMs > TIP_DEBOUNCE_MS) {
    tipCount++;
    totalRainMM += MM_PER_TIP;
    lastTipMs = now;
  }
}

String modbusErrorStr(uint8_t err) {
  switch (err) {
    case 0x00: return "Success";
    case 0x01: return "Illegal Function (check register type)";
    case 0x02: return "Illegal Data Address (check register map)";
    case 0x03: return "Illegal Data Value";
    case 0x04: return "Slave Device Failure";
    case 0xE0: return "Invalid Slave ID";
    case 0xE1: return "Invalid Function";
    case 0xE2: return "Timeout / No Response (check wiring, address, power)";
    case 0xE3: return "Invalid CRC (address collision, bad ground, noise)";
    default:   return "Unknown 0x" + String(err, HEX);
  }
}

// ═══════════════════════════════════════════════════════════════════
//  WIFI / UDP / ESP-NOW
// ═══════════════════════════════════════════════════════════════════
void connectWiFi() {
  if (WiFi.status() == WL_CONNECTED) { wifiOK = true; return; }

  Serial.print("[WiFi] Connecting");
  WiFi.disconnect(true);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 25) {
    delay(400);
    Serial.print(".");
    attempts++;
  }

  if (WiFi.status() == WL_CONNECTED) {
    wifiOK = true;
    WiFi.setSleep(false);   // modem sleep adds up to ~100 ms to UDP round trips
    Serial.printf("\n[WiFi] Connected! IP: %s | RSSI: %d dBm | Channel: %d\n",
                  WiFi.localIP().toString().c_str(), WiFi.RSSI(), WiFi.channel());
  } else {
    wifiOK = false;
    Serial.println("\n[WiFi] Connection timed out. Operating in offline mode.");
  }
}

void startUdp() {
  udp.stop();
  if (udp.begin(CG_PORT_NODE)) {
    Serial.printf("[GATEWAY] UDP port %u open, gateway %s:%u, node id %u\n",
                  CG_PORT_NODE, GATEWAY_HOST, CG_PORT_GATEWAY, NODE_ID);
  } else {
    Serial.println("[GATEWAY] UDP begin FAILED");
  }
}

void initESPNow() {
  esp_now_deinit();
  if (esp_now_init() != ESP_OK) { espNowOK = false; Serial.println("[ESP-NOW] Init FAILED"); return; }

  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, actuatorMAC, 6);
  peer.channel = 0;
  peer.ifidx   = WIFI_IF_STA;
  peer.encrypt = false;
  if (esp_now_add_peer(&peer) != ESP_OK) { espNowOK = false; Serial.println("[ESP-NOW] Add peer FAILED"); return; }

  espNowOK = true;
  uint8_t ch; wifi_second_chan_t sc;
  esp_wifi_get_channel(&ch, &sc);
  Serial.printf("[ESP-NOW] Ready (broadcast) on channel %d | MAC: %s\n", ch, WiFi.macAddress().c_str());
}

/**
 * Called every loop. Never blocks: the radio reconnects in the background
 * (auto-reconnect, plus a nudge every WIFI_RETRY_INTERVAL) while the node keeps
 * measuring and alerting on its own thresholds.
 */
void serviceWiFi(unsigned long now) {
  bool up = WiFi.status() == WL_CONNECTED;
  if (up && !wifiOK) {
    WiFi.setSleep(false);
    Serial.printf("[WiFi] Connected again. IP: %s | RSSI: %d dBm | Channel: %d\n",
                  WiFi.localIP().toString().c_str(), WiFi.RSSI(), WiFi.channel());
    initESPNow();
    startUdp();
  } else if (!up && wifiOK) {
    Serial.println("[WiFi] Connection lost. Alerting on own thresholds; reconnecting in the background.");
    lastWiFiRetryMs = now;
  } else if (!up && now - lastWiFiRetryMs >= WIFI_RETRY_INTERVAL) {
    lastWiFiRetryMs = now;
    Serial.println("[WiFi] Still disconnected; asking the radio to reconnect.");
    WiFi.reconnect();
  }
  wifiOK = up;
}

/** Same rule as v1: escalate immediately, step down only past the hysteresis margin. */
uint8_t computeAlertLevel(uint8_t current, float d) {
  if (d <= 0) return current;
  uint8_t up   = (d <= ALERT_RED_CM) ? 2 : (d <= ALERT_YELLOW_CM) ? 1 : 0;
  uint8_t down = (d <= ALERT_RED_CM + ALERT_HYSTERESIS_CM) ? 2 :
                 (d <= ALERT_YELLOW_CM + ALERT_HYSTERESIS_CM) ? 1 : 0;
  if (up > current)   return up;
  if (down < current) return down;
  return current;
}

bool gatewayAlive() {
  return gatewayEverOk && (millis() - lastGatewayOkMs < GATEWAY_SILENCE_MS);
}

/**
 * Drop everything queued on the UDP socket, e.g. late replies to earlier packets.
 * Arduino-ESP32 2.0.x: parsePacket() returns 0 while the previous datagram still
 * has unread bytes, and flush() discards them, so flush() must come first.
 */
void drainUdp() {
  udp.flush();
  while (udp.parsePacket() > 0) udp.flush();
}

bool sendTelemetry(const cg_telemetry_t& t) {
  udp.beginPacket(gatewayIP, CG_PORT_GATEWAY);
  udp.write((const uint8_t*)&t, sizeof t);
  return udp.endPacket();
}

// Share freshness bits between gateway telemetry and local cloud uploads.
uint16_t sensorFlags() {
  return (dhtOK ? CG_FLAG_DHT_OK : 0) | (ultrasonicOK ? CG_FLAG_ULTRASONIC_OK : 0) |
         (lightOK ? CG_FLAG_LIGHT_OK : 0) | (windOK ? CG_FLAG_WIND_OK : 0) |
         (adsOK ? CG_FLAG_ADS_OK : 0);
}

/**
 * Send this cycle's telemetry and wait up to GATEWAY_REPLY_TIMEOUT ms for the
 * matching command, resending it once after GATEWAY_RESEND_MS. Returns true and
 * sets gatewayLevel on a valid reply.
 */
bool exchangeWithGateway() {
  if (DEMO_V1 || !wifiOK || !gatewayIPValid) return false;

  drainUdp();   // late replies to earlier packets

  cg_telemetry_t t;
  memset(&t, 0, sizeof t);
  t.node_id     = NODE_ID;
  t.flags       = sensorFlags();
  t.seq         = ++telemetrySeq;
  t.uptime_ms   = millis();
  t.distance_cm = curDistance;
  t.temp_c      = curTemp;
  t.hum_pct     = curHum;
  t.wind_ms     = curWind;
  t.light_lux   = curLux;
  t.rain_mm     = curRainMM;
  t.battery_v   = curBattery;
  t.node_level  = ownLevel;
  t.mode        = gatewayAlive() ? CG_MODE_GATEWAY : CG_MODE_FALLBACK;
  t.last_rtt_ms = lastRttMs;
  cg_telemetry_seal(&t);

  unsigned long t0 = millis();
  if (!sendTelemetry(t)) { gwTimeouts++; return false; }
  bool resent = false;

  while (millis() - t0 < GATEWAY_REPLY_TIMEOUT) {
    if (!resent && millis() - t0 >= GATEWAY_RESEND_MS) {
      // WiFi here loses packets in short bursts; the same packet (same seq) once more often
      // gets through. The gateway answers a repeat without counting it as a new reading.
      resent = true;
      sendTelemetry(t);
    }
    int len = udp.parsePacket();
    if (len <= 0) { delay(1); continue; }
    uint8_t buf[sizeof(cg_command_t)];
    int n = udp.read(buf, sizeof buf);
    udp.flush();   // discard the rest of an oversized datagram (see drainUdp)
    cg_command_t c;
    if (len != (int)sizeof buf || n != (int)sizeof buf || cg_command_check(buf, sizeof buf, &c) != CG_OK) {
      gwBad++;
      continue;
    }
    if (c.ack_seq != t.seq || c.node_id != NODE_ID) continue;   // late reply to an older packet

#ifndef CG_DEMO_V1_SLOW_CLOUD_MS
    uploadPolicy.invalidate();  // cg-cloud owns uploads again
#endif

    unsigned long rtt = millis() - t0;
    lastRttMs       = rtt > 0xFFFE ? 0xFFFE : (uint16_t)rtt;
    gatewayLevel    = c.level;
    gatewaySource   = c.source;
    lastGatewayOkMs = millis();
    gatewayEverOk   = true;
    gwReplies++;
    char trend[64] = "";
    if (c.eta_merah_s >= 0)
      snprintf(trend, sizeof trend, " | rising %.1f cm/min, MERAH in ~%.1f min",
               c.rise_cm_min, c.eta_merah_s / 60.0f);
    Serial.printf("[GATEWAY]    #%lu -> %s (%s)%s | decided in %lu us | round trip %lu ms%s\n",
                  (unsigned long)t.seq, LEVEL_NAMES[c.level], SOURCE_NAMES[c.source], trend,
                  (unsigned long)c.decision_us, rtt, resent ? " (sent twice)" : "");
    return true;
  }
  gwTimeouts++;
  lastRttMs = CG_RTT_NONE;
  Serial.printf("[GATEWAY]    #%lu no reply within %lu ms, sent twice (replies %lu, timeouts %lu, bad %lu) | WiFi RSSI %d dBm\n",
                (unsigned long)t.seq, GATEWAY_REPLY_TIMEOUT, (unsigned long)gwReplies,
                (unsigned long)gwTimeouts, (unsigned long)gwBad, WiFi.RSSI());
  return false;
}

void sendAlertToActuator() {
  if (!espNowOK) return;

  AlertPacket p;
  p.magic        = CANALGUARD_MAGIC;
  p.alertLevel   = shownLevel;
  p.distanceCm   = curDistance;
  p.waterLevelCm = (curDistance > 0) ? constrain(SENSOR_HEIGHT_CM - curDistance, 0.0f, SENSOR_HEIGHT_CM) : 0.0f;
  p.seq          = ++espNowSeq;

  esp_err_t r = esp_now_send(actuatorMAC, (uint8_t*)&p, sizeof(p));
  Serial.printf("[ESP-NOW]    Sent #%lu level=%d (%s) dist=%.1f cm %s\n",
                (unsigned long)p.seq, p.alertLevel, LEVEL_NAMES[p.alertLevel], p.distanceCm,
                r == ESP_OK ? "OK" : "FAILED");
}

/** One alert cycle: own level, gateway exchange, display. */
void alertCycle() {
  ownLevel = computeAlertLevel(ownLevel, curDistance);
  bool fresh = exchangeWithGateway();

  if (fresh || gatewayAlive()) {
    // Never show less than the node's own level (safety floor).
    shownLevel = max(gatewayLevel, ownLevel);
    Serial.printf("[ALERT]      mode GATEWAY | gateway %s, own %s -> show %s%s\n",
                  LEVEL_NAMES[gatewayLevel], LEVEL_NAMES[ownLevel], LEVEL_NAMES[shownLevel],
                  fresh ? "" : " (last gateway reply)");
  } else {
    shownLevel = ownLevel;
    Serial.printf("[ALERT]      mode %s | own %s -> show %s\n", DEMO_V1 ? "v1 (demo, no gateway)" : "FALLBACK",
                  LEVEL_NAMES[ownLevel], LEVEL_NAMES[shownLevel]);
  }
  sendAlertToActuator();
}

// ═══════════════════════════════════════════════════════════════════
//  SENSOR READING
// ═══════════════════════════════════════════════════════════════════
void readDHT() {
  float t = dht.readTemperature();
  float h = dht.readHumidity();
  if (isnan(t) || isnan(h)) {
    curTemp = lastGoodTemp;
    curHum  = lastGoodHum;
    dhtOK = false;
    Serial.printf("[DHT22]      Read failed — fallback to: %.1f°C, %.1f%%\n", curTemp, curHum);
    return;
  }
  if (t >= -20.0f && t <= 65.0f) { curTemp = 0.7f * lastGoodTemp + 0.3f * t; lastGoodTemp = curTemp; }
  if (h >= 0.0f && h <= 100.0f)  { curHum  = 0.7f * lastGoodHum  + 0.3f * h; lastGoodHum  = curHum; }
  dhtOK = true;
  Serial.printf("[DHT22]      Temp: %.1f°C | Hum: %.1f%%\n", curTemp, curHum);
}

void readUltrasonic() {
  const int NUM_SAMPLES = 5;
  float samples[NUM_SAMPLES];
  int validCount = 0, timeouts = 0, tooNear = 0, tooFar = 0;
  float ambientTemp = (dhtOK && curTemp > -10.0f && curTemp < 60.0f) ? curTemp : 25.0f;
  float speedOfSound = (331.3f + 0.606f * ambientTemp) / 10000.0f;

  for (int i = 0; i < NUM_SAMPLES; i++) {
    digitalWrite(TRIG_PIN, LOW);
    delayMicroseconds(2);
    digitalWrite(TRIG_PIN, HIGH);
    delayMicroseconds(10);
    digitalWrite(TRIG_PIN, LOW);
    const uint32_t started = micros();
    long duration = pulseIn(ECHO_PIN, HIGH, ULTRASONIC_TIMEOUT_US);
    if (duration > 0) {
      float dist = (duration * speedOfSound) / 2.0f;
      if (dist < 20.0f) ++tooNear;
      else if (dist > 500.0f) ++tooFar;
      else samples[validCount++] = dist;
    } else ++timeouts;
    // Space the JSN-SR04T triggers, including short, successful echoes.
    if (i < NUM_SAMPLES - 1) {
      while (uint32_t(micros() - started) < PING_INTERVAL_US) delay(1);
    }
  }
  Serial.printf("[PING]       valid=%d timeout=%d below20cm=%d above500cm=%d\n",
                validCount, timeouts, tooNear, tooFar);

  if (validCount > 0) {
    for (int i = 0; i < validCount - 1; i++)
      for (int j = i + 1; j < validCount; j++)
        if (samples[i] > samples[j]) { float tmp = samples[i]; samples[i] = samples[j]; samples[j] = tmp; }
    float medianDist = samples[validCount / 2];
    // Seed the smoothing with the first real echo. Starting from the 120 cm default made the
    // first ~20 s after boot look like a fast rise to the gateway's forecast (false early KUNING).
    curDistance = distanceSeeded ? 0.65f * lastGoodDistance + 0.35f * medianDist : medianDist;
    distanceSeeded = true;
    lastGoodDistance = curDistance;
    ultrasonicOK = true;
    Serial.printf("[ULTRASONIC]  %.1f cm (Median of %d valid pings | Temp: %.1f°C | v=%.1f m/s)\n",
                  curDistance, validCount, ambientTemp, speedOfSound * 10000.0f);
  } else {
    curDistance = (lastGoodDistance > 0) ? lastGoodDistance : -1.0f;
    ultrasonicOK = false;
    Serial.printf("[ULTRASONIC]  No echo in range (using fallback: %.1f cm)\n", curDistance);
  }
}

void readLightSensor() {
  node.begin(LIGHT_SENSOR_ADDR, Serial2);
  node.preTransmission(preTransmission);
  node.postTransmission(postTransmission);
  uint8_t res = node.readHoldingRegisters(LIGHT_REG_START, 2);
  if (res == node.ku8MBSuccess) {
    uint32_t rawLux = ((uint32_t)node.getResponseBuffer(0) << 16) | node.getResponseBuffer(1);
    curLux = 0.7f * lastGoodLux + 0.3f * (rawLux / 1000.0f);
    lastGoodLux = curLux;
    lightOK = true;
    Serial.printf("[LIGHT]      %.1f lux\n", curLux);
  } else {
    curLux = lastGoodLux;
    lightOK = false;
    Serial.printf("[LIGHT]      ERROR: %s (using: %.1f lux)\n", modbusErrorStr(res).c_str(), curLux);
  }
}

void readWindSensor() {
  node.begin(WIND_SENSOR_ADDR, Serial2);
  node.preTransmission(preTransmission);
  node.postTransmission(postTransmission);
  uint8_t res = node.readHoldingRegisters(0x0000, 1);
  if (res == node.ku8MBSuccess) {
    float rawWind = node.getResponseBuffer(0) / 10.0f;
    if (rawWind <= 60.0f) {
      curWind = 0.6f * lastGoodWind + 0.4f * rawWind;
      lastGoodWind = curWind;
      windOK = true;
      Serial.printf("[WIND]       %.1f m/s (Raw: %.1f m/s)\n", curWind, rawWind);
    } else {
      curWind = lastGoodWind;
      Serial.printf("[WIND]       Out of bounds: %.1f m/s (clamped)\n", rawWind);
    }
  } else {
    curWind = lastGoodWind;
    windOK = false;
    Serial.printf("[WIND]       ERROR: %s (using: %.1f m/s)\n", modbusErrorStr(res).c_str(), curWind);
  }
}

void readRainGauge() {
  noInterrupts();
  long tips = tipCount;
  float rain = totalRainMM;
  interrupts();
  curRainMM = rain;
  Serial.printf("[RAIN]       Tips: %ld | Total: %.2f mm\n", tips, curRainMM);
}

void readBatteryVoltage() {
  if (!adsOK) { curBattery = lastGoodBattery; return; }
  int32_t adcSum = 0;
  for (int i = 0; i < 8; i++) { adcSum += ads.readADC_SingleEnded(0); delayMicroseconds(150); }
  int16_t avgAdc = adcSum / 8;
  float voltageA0 = avgAdc * 0.000125f;
  float rawBattery = voltageA0 * (133.0f / 33.0f);
  if (rawBattery >= 0.0f && rawBattery <= 16.0f) {
    curBattery = 0.75f * lastGoodBattery + 0.25f * rawBattery;
    lastGoodBattery = curBattery;
    Serial.printf("[BATTERY]    %.2fV (A0: %.3fV | ADC: %d)\n", curBattery, voltageA0, avgAdc);
  } else {
    curBattery = lastGoodBattery;
    Serial.printf("[BATTERY]    Abnormal reading: %.2fV (using fallback)\n", rawBattery);
  }
}

void readAllSensors() {
  Serial.println("\n─── [Sensor Acquisition Cycle] ──────────────────────");
  readDHT();
  readUltrasonic();
  readLightSensor();
  delay(80);
  readWindSensor();
  delay(50);
  readRainGauge();
  readBatteryVoltage();
}

// ═══════════════════════════════════════════════════════════════════
//  FIREBASE (legacy readings plus validity and explicit node mode in FALLBACK)
// ═══════════════════════════════════════════════════════════════════
// Build the payload in the sensor task. The queue owns a fixed-size copy, so
// the worker never reads changing sensor globals or a shared String.
using CloudBody = char[384];
bool buildJsonPayload(CloudBody& json) {
  char mode[96] = {};
  if (!DEMO_V1) {
    int n = snprintf(mode, sizeof mode,
                     "\"node_mode\":\"FALLBACK\",\"node_id\":%u,\"node_level\":\"%s\",",
                     unsigned(NODE_ID), LEVEL_NAMES[ownLevel]);
    if (n < 0 || size_t(n) >= sizeof mode) return false;
  }
  int n = snprintf(json, sizeof json,
                   "{\"temp\":%.1f,\"hum\":%.1f,\"pres\":1013.25,\"wind\":%.1f,"
                   "\"light\":%.1f,\"rain\":%.2f,\"distance\":%.1f,\"battery\":%.2f,"
                   "\"isOnline\":true,\"sensor_flags\":%u,%s\"timestamp\":{\".sv\":\"timestamp\"}}",
                   curTemp, curHum, curWind, curLux, curRainMM, curDistance, curBattery,
                   unsigned(sensorFlags()), mode);
  return n > 0 && size_t(n) < sizeof json;
}

bool firebaseRequest(WiFiClientSecure& client, const char* method, const char* path, CloudBody& json) {
  unsigned long t0 = millis();
#ifdef CG_DEMO_V1_SLOW_CLOUD_MS
  Serial.printf("[Firebase] SIMULATED SLOW CLOUD: %s %s blocks the loop for %d ms first\n",
                method, path, CG_DEMO_V1_SLOW_CLOUD_MS);
  delay(CG_DEMO_V1_SLOW_CLOUD_MS);
#endif
  HTTPClient http;
  String url = String(FIREBASE_URL) + path;
  if (!http.begin(client, url)) {
    Serial.println("[Firebase] HTTP setup failed");
    return false;
  }
  http.setReuse(false);
  http.setConnectTimeout(3000);
  http.addHeader("Content-Type", "application/json");
  http.setTimeout(5000);
  int code = http.sendRequest(method, reinterpret_cast<uint8_t*>(json), strlen(json));
  http.end();
  bool ok = code >= 200 && code < 300;
  Serial.printf("[Firebase] %s %s %s (%d) in %lu ms\n", method, path, ok ? "OK" : "FAILED", code,
                millis() - t0);
  return ok;
}

/**
 * Who uploads right now: the gateway's cg-cloud, or this node after GATEWAY_SILENCE_MS
 * without a gateway reply. Boot counts as the last reply, so a gateway that answers within
 * the first seconds takes over before the node opens its first (slow) HTTPS connection.
 */
bool nodeUploads() {
  static int last = -1;
  unsigned long lastContact = gatewayEverOk ? lastGatewayOkMs : 0;
  bool mine = DEMO_V1 || millis() - lastContact >= GATEWAY_SILENCE_MS;
  if ((int)mine != last) {
    last = mine;
    Serial.println(mine ? "[Firebase] Node uploads by itself (no gateway)"
                        : "[Firebase] Gateway's cg-cloud uploads; node uploads paused");
  }
  return mine;
}

#ifndef CG_DEMO_V1_SLOW_CLOUD_MS
struct CloudJob {
  UploadTicket ticket;
  CloudBody json;
};

static QueueHandle_t uploads = nullptr;

// The worker alone owns the socket. Recheck the ticket before writing both
// headers and body, since Wi-Fi or gateway ownership can change during TLS.
// A request already sent to the server cannot be recalled.
class FallbackClient final : public WiFiClientSecure {
public:
  UploadTicket ticket{};
  bool current() const {
    return uploadPolicy.current(ticket, millis(), GATEWAY_SILENCE_MS, WiFi.status() == WL_CONNECTED);
  }
  size_t write(uint8_t byte) override {
    return write(&byte, 1);
  }
  size_t write(const uint8_t* data, size_t size) override {
    return current() ? WiFiClientSecure::write(data, size) : 0;
  }
};

static void uploadWorker(void*) {
  FallbackClient client;
  client.setInsecure();  // existing prototype TLS settings
  client.setHandshakeTimeout(5);  // seconds, unlike HTTPClient timeouts
  HistoryClock history{millis()};
  CloudJob job;
  for (;;) {
    if (xQueueReceive(uploads, &job, portMAX_DELAY) != pdTRUE) continue;
    client.ticket = job.ticket;
    if (!client.current()) continue;
    if (!firebaseRequest(client, "PUT", "/weather_station.json", job.json)) continue;
    if (history.due(millis(), HISTORY_UPLOAD_INTERVAL) && client.current()) {
      bool ok = firebaseRequest(client, "POST", "/weather_history.json", job.json);
      history.complete(millis(), ok);
    }
  }
}

static void startUploadWorker() {
  // ESP-IDF uses byte stack depths. Allocate exactly one worker and one
  // replaceable snapshot. HTTPS still uses its own transient TLS buffers.
  static StaticQueue_t queueState;
  static uint8_t storage[sizeof(CloudJob)];
  static StaticTask_t workerState;
  alignas(16) static StackType_t stack[12 * 1024];
  uploads = xQueueCreateStatic(1, sizeof(CloudJob), storage, &queueState);
  if (!uploads || !xTaskCreateStaticPinnedToCore(uploadWorker, "cg-upload", sizeof stack,
                                                nullptr, 1, stack, &workerState, 0)) {
    uploads = nullptr;
    Serial.println("[Firebase] Worker unavailable, sensor and alert loop still active");
  }
}

static void queueFallback(UploadTicket ticket) {
  if (!uploads || !wifiOK || !nodeUploads()) return;
  CloudJob job{ticket, {}};
  if (!buildJsonPayload(job.json)) {
    Serial.println("[Firebase] Snapshot too large");
    return;
  }
  if (uploadPolicy.publish(job.ticket, !gatewayAlive(), WiFi.status() == WL_CONNECTED))
    xQueueOverwrite(uploads, &job);
}
#endif

// ═══════════════════════════════════════════════════════════════════
//  SETUP
// ═══════════════════════════════════════════════════════════════════
void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("==================================================");
  Serial.println("   CanalGuard Sensor Node v2 (QNX gateway link)   ");
#ifdef CG_DEMO_V1_SLOW_CLOUD_MS
  Serial.printf("   DEMO BUILD: v1 behaviour, simulated %d ms slow cloud\n", CG_DEMO_V1_SLOW_CLOUD_MS);
#endif
  Serial.println("==================================================");

  pinMode(RS485_RTS, OUTPUT);
  digitalWrite(RS485_RTS, LOW);
  pinMode(RAIN_PIN, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(RAIN_PIN), onRainTip, FALLING);

  dht.begin();
  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);
  digitalWrite(TRIG_PIN, LOW);

  if (ads.begin()) { ads.setGain(GAIN_ONE); adsOK = true; Serial.println("[INIT] ADS1115 OK"); }
  else             { adsOK = false;         Serial.println("[INIT] ADS1115 FAILED — check I2C (SDA 21, SCL 22)"); }

  Serial2.begin(BAUD_RATE, SERIAL_8N1, RS485_RX, RS485_TX);
  node.begin(LIGHT_SENSOR_ADDR, Serial2);
  node.preTransmission(preTransmission);
  node.postTransmission(postTransmission);

  // Log why the WiFi link drops (e.g. 200 = beacon timeout, 201 = AP not found).
  WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t info) {
#ifndef CG_DEMO_V1_SLOW_CLOUD_MS
    uploadPolicy.invalidate();
#endif
    Serial.printf("[WiFi] Disconnected, reason %u\n", info.wifi_sta_disconnected.reason);
  }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);

  gatewayIPValid = gatewayIP.fromString(GATEWAY_HOST);
  if (!gatewayIPValid) Serial.printf("[GATEWAY] Bad GATEWAY_HOST '%s' — running in FALLBACK only\n", GATEWAY_HOST);

  connectWiFi();
  initESPNow();
  startUdp();
#ifdef CG_DEMO_V1_SLOW_CLOUD_MS
  wifiClient.setInsecure();
#else
  startUploadWorker();
#endif

  delay(2000);
  Serial.println("=========== Entering Main Execution Loop ==========\n");
}

// ═══════════════════════════════════════════════════════════════════
//  LOOP
// ═══════════════════════════════════════════════════════════════════
void loop() {
  unsigned long now = millis();

  serviceWiFi(now);

  if (now - lastSensorReadMs >= SENSOR_READ_INTERVAL) {
    const unsigned long interval = lastSensorReadMs ? now - lastSensorReadMs : 0;
    lastSensorReadMs = now;
#ifndef CG_DEMO_V1_SLOW_CLOUD_MS
    auto ticket = uploadPolicy.begin(now);
#endif
    readAllSensors();
    const unsigned long acquired = millis() - now;
    alertCycle();
    Serial.printf("[CYCLE]      interval=%lu ms acquisition=%lu ms through_alert=%lu ms\n",
                  interval, acquired, millis() - now);
#ifndef CG_DEMO_V1_SLOW_CLOUD_MS
    queueFallback(ticket);
#endif
  }

#ifdef CG_DEMO_V1_SLOW_CLOUD_MS
  // Retain the intentionally blocking v1 demonstration for comparison.
  bool upload = wifiOK && nodeUploads();
  CloudBody json;

  if (upload && now - lastLiveUploadMs >= LIVE_UPLOAD_INTERVAL) {
    lastLiveUploadMs = now;
    if (buildJsonPayload(json)) firebaseRequest(wifiClient, "PUT", "/weather_station.json", json);
  }

  if (upload && firstHistoryDone && now - lastHistoryUploadMs >= HISTORY_UPLOAD_INTERVAL) {
    lastHistoryUploadMs = now;
    if (buildJsonPayload(json)) firebaseRequest(wifiClient, "POST", "/weather_history.json", json);
  }
  if (!firstHistoryDone && lastSensorReadMs > 0) {
    firstHistoryDone = true;
    lastHistoryUploadMs = now;
  }
#endif

  delay(10);
}
