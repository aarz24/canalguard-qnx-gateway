# Architecture and target environment

## Target environment (recorded 2026-12-09)

| | |
|---|---|
| QNX | `QNX canalguard 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64` (QNX SDP 8.0, installed with QNX Software Center 2.0.4) |
| Toolchain | `qcc` from SDP 8.0, GCC 12.2.0, variant `gcc_ntox86_64` |
| Target | VirtualBox 7.2.22 VM built by `mkqnximage --type=vbox --arch=x86_64 --cpu=2 --ram=1G` (see `gateway/scripts/build-vm.ps1`) |
| Host | Windows 10, Intel Core i7-8665U (4 cores / 8 threads), 16 GB RAM |
| Network | `vtnet0`: VirtualBox host-only, DHCP from VirtualBox (SSH from the PC). `vtnet1`: bridged to the PC's WiFi, DHCP from the home router (reachable by the ESP32). Both virtio-net, driven by `io-sock -d vtnet_pci`. |

### Priorities observed on the target

From `pidin` on a freshly booted image:

| Process | Priority / policy |
|---|---|
| `io-sock` (network stack, all threads) | 21, round-robin |
| `sshd` and shells | 10, round-robin |

This fixes the priority plan for the gateway:

| Part | Scheduling | Priority |
|---|---|---|
| Alert-decision thread | SCHED_FIFO | 50 |
| Packet-receive thread | SCHED_FIFO | 40 |
| `io-sock` | round-robin | 21 (default) |
| `cg-hog` CPU load for stress tests | SCHED_FIFO | 15, must stay below `io-sock` |
| `cg-cloud` uploader, shells | default | 10 |

If a CPU hog ran at or above 21 on every core, `io-sock` could not deliver packets, and no
priority inside the gateway could help. `cg-hog` will refuse to run at or above `io-sock`'s
priority.

## Data flow

```
ESP32 sensor node --(UDP telemetry, port 5005)--> canalguardd on QNX
ESP32 sensor node <--(UDP command, same socket)--- canalguardd
ESP32 sensor node --(ESP-NOW AlertPacket)-------> 3-color display node
```

The wire format is in `proto/canalguard_proto.h`: packed little-endian structs, CRC-32
(zlib) over every byte before the CRC field, 52-byte telemetry and 32-byte command.
`tools/cg_probe.py` is a second, independent implementation in Python used to cross-check it.

## Current state

- `canalguardd` (single-threaded): validates packets, keeps per-node state, decides with the
  firmware's thresholds and hysteresis, replies to the sender. Duplicate or out-of-order
  packets are answered but never change the level. A missing ultrasonic reading holds the
  level (source `sensor-lost`).
- `cg-sim` plays a sensor node; `gateway/test/e2e.sh` runs six scenarios on the target.

### Results so far

- Unit tests: 88 checks pass on the host (w64devkit GCC 16.2) and on QNX.
- End-to-end on the target (gateway in VirtualBox fallback mode on top of Hyper-V, before
  real-time threads): all six scenarios pass. Decision time max 48 us for valid packets,
  987 us once during the corrupt-packet run. Round trip through `io-sock` on loopback averages
  about 1 ms.
- From Windows over the WiFi bridge (`tools/cg_probe.py 192.168.1.4`): replies decode
  correctly, round trip 0.4 to 1.2 ms.
