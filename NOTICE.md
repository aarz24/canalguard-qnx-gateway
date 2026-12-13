# Third-party components

None of these are copied into this repository. They are linked from the QNX SDP,
downloaded by a script, or fetched by PlatformIO at build time.

## QNX gateway (`gateway/`)

| Component | Version | License | How it is used |
|---|---|---|---|
| QNX SDP 8.0 (OS, C library, `io-sock`, `mkqnximage`) | 8.0 | QNX license (free non-commercial license for this project) | build toolchain and target OS |
| libcurl | 8.8.0 | curl license (MIT-style) | linked by `cg-cloud` from the QNX SDP |
| OpenSSL | 3.0.22 | Apache License 2.0 | TLS for libcurl, from the QNX SDP |
| Mozilla CA certificate bundle (`cacert.pem` from curl.se) | as downloaded | MPL 2.0 | downloaded by `gateway/scripts/get-cacert.ps1` into `third_party/` (gitignored) |

## Sensor-node firmware (`firmware/sensor_node/`)

| Component | Version | License |
|---|---|---|
| Arduino core for ESP32 (espressif32 platform) | 2.0.17 | LGPL 2.1 |
| ModbusMaster | 2.0.1 | Apache License 2.0 |
| DHT sensor library (Adafruit) | 1.4.7 | MIT |
| Adafruit Unified Sensor | 1.1.15 | Apache License 2.0 |
| Adafruit ADS1X15 | 2.6.2 | BSD |
| Adafruit BusIO | 1.17.4 | MIT |

## Optional companion, presentation and tools

- The isolated card uses Flutter and Dart. The pre-existing full app integrates Firebase Realtime Database, Authentication, Cloud Messaging, Google Sign-In, Gemini and Open-Meteo. No service keys are needed for the native lab or offline viewer.
- The evidence viewer uses original HTML, JavaScript, CSS and SVG, with a Python standard-library build step. Playwright with Microsoft Edge is used for local UI checks. The optional ESP32 logger uses pySerial.
- Bench firmware and the app build on earlier CanalGuard work. The QNX services and integration are new. Kiro and OpenAI Codex assisted coding, documentation and testing. Presentation tooling uses FFmpeg via imageio-ffmpeg. No QNX SDK binaries, private configuration or third-party video assets are distributed here.
