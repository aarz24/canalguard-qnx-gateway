# CanalGuard app: gateway card

The CanalGuard Flutter app (a separate repository) shows the QNX gateway's decision on its
dashboard. The files here are copies of what was added to the app, so the whole integration
can be read from this repository.

| File | What it does |
|---|---|
| `lib/models/gateway_status.dart` | Parses `weather_station/gateway` as uploaded by `cg-cloud`; decides whether it is live (uploaded within 15 s by the Firebase server clock, and the node in `GATEWAY` mode) |
| `lib/widgets/gateway_card.dart` | The dashboard card: level, why (threshold, rise-rate forecast or lost sensor), forecast, latency p99 / max, deadline misses, age of the last upload; or "gateway not connected, node in FALLBACK" |
| `test/gateway_status_test.dart`, `test/gateway_card_test.dart` | Parsing, freshness with a skewed device clock, labels, the AI risk floor, the prompt text, and the card's live, no-rise, stale and missing states |

Changes to existing app files:

- `lib/services/firebase_service.dart`: `gatewayStream` (listens to `weather_station/gateway`)
  and `serverTimeOffsetStream` (`.info/serverTimeOffset`, to judge the upload's age by the
  server clock instead of the phone's).
- `lib/services/app_state.dart`: subscribes to both in `_connectFirebase()`, exposes
  `gateway` and `serverOffsetMs`, cancels the subscriptions in `dispose()`.
- `lib/screens/dashboard_screen.dart`: a "Gateway Real-Time" section with the card, right after
  the canal cross-section.
- `lib/services/gemini_service.dart` (AI advises, QNX decides): the flood-risk analysis and the
  CanalBot chat get the gateway's live decision in their prompts, and the analysis' risk is
  never shown lower than that decision (KUNING at least SEDANG, MERAH at least TINGGI).
  `app_state.dart` passes the decision only while the gateway is live.

The app's text is in Indonesian, like the rest of the dashboard. `flutter analyze` reports no
issues and `flutter test` passes (Flutter 3.44.5, Dart 3.12.2).
