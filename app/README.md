# The CanalGuard Flutter companion

This standalone package exercises the gateway card, alert levels and freshness logic from the existing CanalGuard app. The QNX gateway runs independently. The package has no Firebase configuration, API key, authentication or cloud writes.

With Flutter 3.44.5 installed, run these commands from this directory.

```sh
flutter pub get
flutter test
```

## What the card says

| Indonesian display | Meaning |
|---|---|
| AKTIF | Recent upload, node reports GATEWAY mode |
| FALLBACK | Recent upload, node explicitly reported local operation |
| DATA LAMA | Upload older than 15 seconds. The current node mode is unknown |
| BELUM DIKETAHUI | No verifiable mode report |
| HIJAU / KUNING / MERAH | Green / yellow / red |
| tidak tersedia | Sensor unavailable |
| Latensi p99 / Maksimum / Lewat tenggat | Gateway p99 / maximum / missed deadlines |

The full companion reads the parent `weather_station` snapshot atomically so each gateway decision stays paired with its measurement. It uses the Firebase server time offset to assess freshness. A missing gateway field alone cannot prove fallback. Sensor flags are optional for older uploads. With an invalid distance the card can show a held decision but suspends the forecast.

The threshold state follows the firmware's 50 cm yellow and 30 cm red limits with a 3 cm release margin. A predictive yellow does not change that threshold memory. `LiveStation` invalidates pending AI advice after a change of decision, mode, sensor health or freshness. The optional full app keeps the AI assessment separate from the measured status. AI text is advisory and cannot control the display.

The app and dashboard predate the gateway. The QNX integration adds the gateway card, health flags, freshness and decision tests. The minimal theme here only supplies its colors. The full app uses Firebase, Gemini, Flutter and the existing ESP32 integration.
