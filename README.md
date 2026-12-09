# CanalGuard QNX Gateway

A real-time flood-alert gateway for the CanalGuard canal monitor, running on QNX 8.0.
An ESP32 sensor node sends water-level telemetry over UDP. The gateway decides the alert
level on high-priority QNX threads and sends it back to the node, which drives a 3-color
flood display. Cloud uploads run in a separate low-priority process, so a slow network
can't delay an alarm.

> Work in progress for the QNX Global Hackathon (December 2026). Build and run steps,
> the QNX APIs used, and timing results are added here as each part lands.

| | |
|---|---|
| QNX version | QNX SDP 8.0 |
| Target | x86_64 VirtualBox VM built with `mkqnximage` |
| Toolchain | `qcc` from QNX SDP 8.0 |

## Layout

- `proto/`: UDP wire format shared by the ESP32 firmware and the gateway
- `gateway/`: QNX gateway sources, unit tests and build files

## Unit tests on the build machine

The alert logic and wire format are plain C, so their tests also run on Windows or Linux
with any GCC:

```sh
make -C gateway host-test
```

## License

MIT, see [LICENSE](LICENSE).
