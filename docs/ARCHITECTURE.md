# Architecture and target environment

Current timing results are in [TIMING.md](TIMING.md); raw output in [results/](results/).

## Data flow

```
                         telemetry every 3 s (UDP 5005, 52 bytes, CRC-32)
  ESP32 sensor node  ------------------------------------------------>  canalguardd   (QNX 8.0)
  water distance,    <------------------------------------------------   cg-rx    FIFO 40: receive, validate
  weather sensors        command: level, source, rise rate, ETA          cg-alert FIFO 50: decide, reply
        |                (32 bytes, CRC-32)                              /dev/canalguard resource manager
        | ESP-NOW                                                               |
        v                                                                       | devctl(DCMD_CANALGUARD_STATUS)
  3-color flood display                                                         v
                                                                         cg-cloud      (priority 10)
                                                                                | HTTPS (libcurl, OpenSSL)
                                                                                v
                                    Firebase Realtime Database: /weather_station, /weather_history
                                                                                |
                                                                                v
                                                   CanalGuard Flutter app (dashboard + gateway card)
```

- The node requests the higher of the gateway's level and its own. After 10 s without a
  reply it uses local thresholds and hands snapshots to its own Firebase upload task.
- The wire format is in `proto/canalguard_proto.h`: packed little-endian structs, CRC-32
  (zlib) over every byte before the CRC field. `tools/cg_probe.py` is a second, independent
  implementation in Python used to cross-check it.

## Target environment (recorded 2026-12-09)

| | |
|---|---|
| QNX | `QNX canalguard 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64` (QNX SDP 8.0, installed with QNX Software Center 2.0.4) |
| Toolchain | `qcc` from SDP 8.0, GCC 12.2.0, variant `gcc_ntox86_64` |
| Target | VirtualBox 7.2.22 VM built by `mkqnximage --type=vbox --arch=x86_64 --cpu=2 --ram=1G` (see `gateway/scripts/build-vm.ps1`), VT-x with nested paging |
| Host | Windows 10, Intel Core i7-8665U (4 cores / 8 threads), 16 GB RAM, High performance power plan |
| Network | `vtnet0`: VirtualBox host-only, DHCP from VirtualBox (SSH from the PC). `vtnet1`: bridged to the PC's WiFi, DHCP from the home router (reachable by the ESP32, and the route to the internet). Both virtio-net, driven by `io-sock -d vtnet_pci`. |
| Image | One user, root, SSH key login only (no test users). `gateway/vm/post_start.custom` starts `canalguardd` and the `cg-cloud` restart loop at boot once they are deployed to `/data/canalguard`. |

## Priorities

`pidin` on a freshly booted image shows `io-sock` (the network stack, all threads) at 21
round-robin, and `sshd` and shells at 10 round-robin. The priority plan follows from that:

| Part | Scheduling | Priority |
|---|---|---|
| `cg-alert` thread (decisions) | SCHED_FIFO | 50 |
| `cg-rx` thread (packet input) | SCHED_FIFO | 40 |
| `io-sock` | round-robin | 21 (default) |
| `cg-hog` CPU load for stress tests | SCHED_FIFO | 15, must stay below `io-sock` |
| `cg-report` thread, `cg-cloud` uploader, shells | default | 10 |
| `cg-resmgr` thread | the client's | runs each request at the priority of the process that sent it |

Incoming packets are processed by `io-sock` at priority 21 before `cg-rx` sees them. If a CPU
hog ran at or above 21 on every core, no priority inside the gateway could help, so `cg-hog`
refuses to run at or above `io-sock`'s priority.

## Gateway threads (`gateway/src/canalguardd.c`)

| Thread | Scheduling | Blocks in | Job |
|---|---|---|---|
| `cg-alert` | SCHED_FIFO 50 | `MsgReceivePulse()` on a private channel | Decide the level, send the command, record the latency; every 500 ms, check which nodes went silent |
| `cg-rx` | SCHED_FIFO 40 | `recvmsg()`, REPLY-blocked on `io-sock` | Stamp each packet with `ClockCycles()`, check size, magic, version, CRC-32 and ranges, hand it over |
| `cg-resmgr` | the client's priority | `MsgReceive()` in `dispatch_block()` | Serve `/dev/canalguard` (see below) |
| `cg-report` | default (10) | `nanosleep()` | Print queued events, and a latency summary every 10 s |
| main | default (10) | `sigwait()` | Setup; final summary on SIGINT or SIGTERM |

- **Hand-off from `cg-rx` to `cg-alert`:** a lock-free single-producer/single-consumer ring
  (`gateway/src/spsc_ring.h`) plus a pulse (`MsgSendPulse()`). `cg-alert` drains the ring on
  every pulse, so even a lost pulse only delays a packet until the next 500 ms tick.
- **Fixed priority:** by default a QNX thread that receives a message or pulse takes on the
  sender's priority. The alert channel is created with `_NTO_CHF_FIXED_PRIORITY`, so pulses
  from the priority-40 `cg-rx` don't lower `cg-alert` below 50. The gateway checks this at run
  time with `SchedGet()` and reports the priority it saw.
- **Link check:** a kernel timer (`timer_create()` with `SIGEV_PULSE_INIT`) sends a pulse to the
  same channel every 500 ms. A node with no valid packet for 10 s is reported OFFLINE (its level
  is kept); its next packet brings it back ONLINE.
- **No blocking I/O on the alert path:** `cg-alert` never prints or touches files and
  terminals. Events go through a second lock-free ring to `cg-report`.
- **Shared state:** the node table and the latency histogram (`gateway/src/latency.c`) are
  protected by a mutex created with `PTHREAD_PRIO_INHERIT`.
- **Memory:** `mlockall(MCL_CURRENT | MCL_FUTURE)`, so the alert path never page-faults.
- **Latency** is measured from the moment `io-sock` received the packet (`SO_TIMESTAMP` with
  `SO_TS_CLOCK = SO_TS_MONOTONIC`, so time spent waiting in the socket buffer counts) to
  `sendto()` returning in `cg-alert`. A decision slower than the deadline (default 10 ms, `-d`)
  is a miss.
- **`-N`** runs every thread at the default priority, for comparison runs under load.

## `/dev/canalguard` resource manager (`gateway/src/resmgr.c`)

`canalguardd` registers three files in the QNX pathname space with `resmgr_attach()`:

| File | Read | Write | `devctl()` |
|---|---|---|---|
| `/dev/canalguard/status` | JSON snapshot (levels, forecast, sensor values, latency) | no | `DCMD_CANALGUARD_STATUS` returns the same snapshot as a `cg_status_t` (used by `cg-cloud`) |
| `/dev/canalguard/stats` | the same as plain text | no | no |
| `/dev/canalguard/ctl` | no | `reset` clears counters and latency histograms | no |

- Every request is a QNX message handled by the `cg-resmgr` thread. Its channel keeps QNX's
  default priority inheritance, so a request runs at the priority of the client that sent it:
  a priority-10 `cat` is served at 10 and can't take CPU time from the priority-50 alert thread.
- Each open file gets its own snapshot, taken at the first read, so a reader sees consistent data.
- The snapshot takes the shared mutex for a few microseconds; it is a `PTHREAD_PRIO_INHERIT`
  mutex, so if the alert thread needs it meanwhile, the reader is raised to 50 until it lets go.
- `gateway/test/resmgr_check.sh` checks the files and ctl commands, then reads the status file
  in two priority-10 loops while a node sends 600 packets at 20 Hz (results in TIMING.md).

## Cloud uploader (`gateway/src/cg_cloud.c`)

`cg-cloud` is a separate process at the default priority 10. A slow network, DNS, a TLS
handshake or a crash in it can't delay an alert decision: it shares no thread, lock or socket
with `canalguardd`, and its only link to the gateway is a QNX message.

- **Reading the gateway's state:** every 3 s, `devctl(fd, DCMD_CANALGUARD_STATUS, ...)` on
  `/dev/canalguard/status` copies a `cg_status_t` snapshot from the gateway. The request is
  served by `cg-resmgr` at `cg-cloud`'s priority (10).
- **Live reading:** when the node's sequence number has changed, an HTTPS PUT replaces
  `/weather_station.json` with the fields the CanalGuard app already reads (temp, hum, pres,
  wind, light, rain, distance, battery, isOnline, server timestamp) plus a `gateway` object:

  | Field | Meaning |
  |---|---|
  | `os` | `QNX 8.0` |
  | `node_id`, `node_seq`, `node_mode` | the node, its last reading's sequence number, `GATEWAY` or `FALLBACK` as it reported |
  | `level`, `level_num`, `source` | the gateway's decision: `HIJAU`/`KUNING`/`MERAH` (0/1/2), from `threshold`, `predictive` or `sensor-lost` |
  | `rise_cm_min`, `eta_merah_s` | rise-rate estimate; seconds to MERAH, or `null` without a clear rise |
  | `decisions`, `deadline_misses`, `deadline_us` | decisions since the gateway started, how many were slower than the deadline |
  | `latency_p99_us`, `latency_max_us` | decision latency since the gateway started |
  | `uptime_s`, `updated_at` | gateway uptime; Firebase server time of this upload |

- **History:** every 60 s the same reading is POSTed to `/weather_history.json`.
- **When the node is offline** (no valid packet for 10 s) `cg-cloud` stops uploading. A
  powered node with Wi-Fi can send its own PUT after losing gateway replies. That PUT
  replaces the `gateway` field with top-level `node_mode`, `node_level`, `node_id` and
  `sensor_flags`. Check the timestamp before interpreting any last known mode.
- **HTTPS:** libcurl 8.8.0 with OpenSSL 3.0 from QNX SDP 8.0. The server certificate is
  verified against the Mozilla CA bundle (`third_party/cacert.pem`, downloaded by
  `gateway/scripts/get-cacert.ps1` and checked against curl.se's SHA-256). Connect timeout 3 s,
  whole request 5 s.
- **Settings:** `cloud.conf` (gitignored, see `gateway/cloud.conf.example`) holds the Firebase
  URL and the CA file path.
- **Fault injection:** SIGUSR1 toggles a simulated 10 s network stall before each upload.
  `gateway/test/cloud-bg.sh` runs `cg-cloud` in a loop that restarts it 2 s after it exits or is
  killed. `gateway/test/cloud_check.sh` stalls, kills and restarts it while a simulated node
  sends 600 packets (results in TIMING.md).

## Sensor node firmware v2 (`firmware/sensor_node`)

The node uses the v1 hardware and aims to start a measurement every 3 s.

1. Read the sensors and compute the node's own level (same thresholds as v1).
2. Send a `cg_telemetry_t` to the gateway and wait up to 300 ms for the matching command. With
   no reply after 150 ms, send the same packet once more: the home WiFi loses packets in short
   bursts, and the gateway answers a repeat without counting it as a new reading.
3. Request the higher of the gateway's level and the node's own level using the same
   ESP-NOW packet as v1. A successful send request cannot confirm physical display motion.

- **GATEWAY / FALLBACK:** after 10 s without a reply, the node reports FALLBACK and uses only its
  own level. The first reply brings it back to GATEWAY.
- **Uploads.** While the gateway answers, `cg-cloud` uploads. After 10 s of silence, measured
  from boot or the latest acknowledged packet, the ESP32 queues fallback uploads if Wi-Fi
  is connected. The normal sensor loop never waits for HTTPS.
- **WiFi** reconnects in the background; the node keeps measuring and alerting meanwhile.
- **Smoothing** of the distance starts from the first real echo. Starting from v1's 120 cm
  default looked like a fast rise to the forecast for the first ~20 s after boot.
- **Demo build** (`pio run -e esp32dev_slowcloud`): v1 behaviour (no gateway, alerts and uploads
  in one loop) with every Firebase request blocking 5 s first, like a request that runs into
  its timeout. Only for "before" footage.

### Reading the USB diagnostics

The normal build prints `[PING]` once per group of five ultrasonic triggers. It spaces them
at least 60 ms apart and waits up to 35 ms for each echo. The four counts cover valid
distances, timeouts, distances below 20 cm and distances above 500 cm. With zero valid
pings, the node holds its last distance or the initial default and clears the ultrasonic
validity bit. The displayed distance is smoothed, so it can lag a moving target.

The `[CYCLE]` line reports milliseconds between measurement starts, time spent reading
the sensors and elapsed time through the alert request. The first interval is zero.
The two RS485 reads can still time out during acquisition. These figures measure the
ESP32 loop separately from QNX decision latency and from the mechanical response.

### Direct uploads during fallback

One FreeRTOS task owns the HTTPS client. It receives a fixed-size copy of the latest
snapshot through a one-slot queue. A new snapshot, a gateway acknowledgment or Wi-Fi
loss invalidates an older upload ticket. The task rechecks ownership and the 10 s age
limit before each HTTP write. A request already sent can still complete. After a
successful live PUT, history is eligible every 60 s. An unsuccessful history POST
leaves it due for the next current reading.

The node sets separate timeouts of 3 s for connecting, 5 s for the TLS handshake and
5 s for HTTP reads. These settings do not bound the entire transaction. The ESP32
prototype skips certificate verification on this fallback path.

Run the queue policy test from `firmware/sensor_node` on a host with a C++11 compiler.
It checks upload ownership, replacement, expiry across timer rollover and history retry.

```sh
mkdir -p build
g++ -std=c++11 -Wall -Wextra test/fallback_policy_test.cpp -o build/fallback-test
./build/fallback-test
```

## Rise-rate forecast and early KUNING (`gateway/src/forecast.c`, `gateway/src/gateway_core.c`)

- Each node keeps at most one distance sample per second from the last 90 s of node time. A
  least-squares line through them gives the rise rate in cm/min and its standard error.
- A **clear rise** is at least 1 cm/min and at least 3 standard errors (so noise doesn't count).
- **Time to MERAH** is (distance - 30 cm) / rise rate. It is sent to the node (`eta_merah_s`)
  once the rise has been clear for 3 decisions in a row, and is -1 (`null` in JSON) otherwise.
- **Early KUNING:** while the measured level is still HIJAU, the gateway raises KUNING (source
  `predictive`) when there is a clear rise that reaches MERAH within 10 min, for 3 decisions in a
  row. It clears after 3 decisions without.
- **MERAH only comes from a measured distance**, never from the forecast.
- Unit tests cover the rate on straight and noisy series, the 90 s window, 32-bit uptime
  wraparound, node reboots, the 10-minute rule, 20 runs of noisy water at 51 cm and 60 cm (no
  early warning, an ETA in 3 of 4000 decisions and never within 10 min), slow creep (a rate but
  no ETA), falling water, and clearing when the rise stops.
- End to end on QNX (`e2e.sh`, scenario `flood-slow`: 4 cm/min from 80 cm, 3 s readings played
  fast): `HIJAU -> KUNING at 69.6 cm (predictive), rising 4.0 cm/min, MERAH in ~9.9 min`, about
  5 minutes of node time before the water reached 50 cm.

## Network setup notes

- **Same WiFi band.** The home router (ZTE F670L) did not pass traffic between its 2.4 GHz and
  5 GHz clients, and the ESP32 only has 2.4 GHz. The PC running the VM is therefore set to
  2.4 GHz only (Intel adapter setting "802.11a/b/g Wireless Mode" = "2.4GHz 802.11b/g").
- **Bridge after WiFi restarts.** If the PC's WiFi adapter restarts (sleep, band change), the
  VM's bridged NIC stops passing traffic. `gateway/scripts/vm-wifi-reattach.ps1` re-attaches it
  and renews the address.
- **Fallback that also works:** VirtualBox NAT on NIC 2 with a UDP 5005 forward
  (`VBoxManage controlvm canalguard natpf2 "cgudp,udp,,5005,,5005"`); the node then sends to the
  PC's WiFi address. Needs an inbound Windows Firewall rule for UDP 5005.

## Measurement history

Earlier measurements, kept for comparison. They were taken with older builds; TIMING.md has
the current ones.

- **2026-12-09, VirtualBox on top of Hyper-V ("NEM" mode, every guest exit goes through the
  Windows hypervisor):** `rt_check.sh` p50 60 us, p99 651 us, p99.9 1709 us, max 2191 us,
  0 misses in 1200 decisions; a 100 ms sleep measured 104.76 ms. Latency was then counted from
  `recvfrom()` returning, without the socket-buffer wait.
- **2026-12-09 15:20, VT-x (Hyper-V off):** `rt_check.sh` p50 76 us, p99 313 us, p99.9 528 us,
  max 554 us, 0 misses; a 100 ms sleep measured 100.56 ms. `ClockCycles()` runs at
  2,113,466,753 per second.
- **Power plan:** under the Balanced plan at night (CPU at 45 % of nominal speed) one decision
  took 11.9 ms. With High performance: p50 41 us, p99 133 us, max 315 us.
- **First real-node run (2026-12-10 01:10):** every 3 s cycle got a reply, decision time 43 to
  116 us, round trip seen by the node 8 to 40 ms over WiFi.
- **From Windows over the WiFi bridge** (`tools/cg_probe.py 192.168.1.4`, single-threaded
  gateway v1): round trip 0.4 to 1.2 ms.
