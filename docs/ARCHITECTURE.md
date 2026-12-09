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

The gateway's priority plan follows from that:

| Part | Scheduling | Priority |
|---|---|---|
| `cg-alert` thread (decisions) | SCHED_FIFO | 50 |
| `cg-rx` thread (packet input) | SCHED_FIFO | 40 |
| `io-sock` | round-robin | 21 (default) |
| `cg-hog` CPU load for stress tests | SCHED_FIFO | 15, must stay below `io-sock` |
| `cg-report` thread, `cg-cloud` uploader, shells | default | 10 |

Incoming packets are processed by `io-sock` at priority 21 before `cg-rx` sees them. If a CPU
hog ran at or above 21 on every core, no priority inside the gateway could help, so `cg-hog`
will refuse to run at or above `io-sock`'s priority.

## Data flow

```
ESP32 sensor node --(UDP telemetry, port 5005)--> canalguardd on QNX
ESP32 sensor node <--(UDP command, same socket)--- canalguardd
ESP32 sensor node --(ESP-NOW AlertPacket)-------> 3-color display node
```

The wire format is in `proto/canalguard_proto.h`: packed little-endian structs, CRC-32
(zlib) over every byte before the CRC field, 52-byte telemetry and 32-byte command.
`tools/cg_probe.py` is a second, independent implementation in Python used to cross-check it.

## Gateway threads (`gateway/src/canalguardd.c`)

| Thread | Scheduling | Blocks in | Job |
|---|---|---|---|
| `cg-alert` | SCHED_FIFO 50 | `MsgReceivePulse()` on a private channel | Decide the level, send the command, record the latency; every 500 ms, check which nodes went silent |
| `cg-rx` | SCHED_FIFO 40 | `recvfrom()`, REPLY-blocked on `io-sock` | Stamp each packet with `ClockCycles()`, check size, magic, version, CRC-32 and ranges, hand it over |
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
- **Latency** is measured from `recvfrom()` returning in `cg-rx` to `sendto()` returning in
  `cg-alert`. A decision slower than the deadline (default 10 ms, `-d`) is a miss.
- **`-N`** runs every thread at the default priority, for comparison runs under load.

## Results

Measured 2026-12-09 with VirtualBox in its fallback mode on top of Hyper-V ("NEM", where every
guest exit goes through the Windows hypervisor). To be re-measured with VT-x once Hyper-V is off.

- **Unit tests:** 170 checks pass on the host (w64devkit GCC 16.2) and on QNX.
- **`gateway/test/rt_check.sh`:** `pidin` shows `cg-alert` at `50f RECEIVE` and `cg-rx` at
  `40f REPLY` (blocked on `io-sock`). A simulated node sending 1200 packets at 20 Hz got 1200
  valid replies. Latency p50 60 us, p99 651 us, p99.9 1709 us, max 2191 us, 0 misses of the
  10 ms deadline. `cg-alert`'s effective priority while handling pulses: 50.
- **`gateway/test/e2e.sh`:** all seven scenarios pass. Node 7 was reported OFFLINE 10.2 s after
  its last packet and back ONLINE when packets resumed after 11.1 s. 14 corrupted packets were
  rejected (12 by CRC, 2 by version) and got no reply.
- **Clock:** `ClockCycles()` runs at 2,113,466,753 per second; a 100 ms sleep measured 104.76 ms
  by both `clock_gettime()` and `ClockCycles()`.
- **From Windows over the WiFi bridge** (`tools/cg_probe.py 192.168.1.4`, single-threaded
  gateway v1): replies decode correctly, round trip 0.4 to 1.2 ms.

### With the real sensor node (2026-12-10 01:10)

ESP32 sensor node (firmware v2, `firmware/sensor_node`) on the home WiFi at 192.168.1.5, gateway
VM bridged to the same WiFi at 192.168.1.4. Every 3 s cycle got a reply: decision time in the
command 43 to 116 us, gateway-measured `recvfrom()` to `sendto()` 350 to 500 us, round trip
seen by the node 8 to 40 ms (over WiFi). The node runs in `mode GATEWAY` and drives the 3-color
display through ESP-NOW.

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
- `gateway/test/resmgr_check.sh` (on the target): the files and ctl commands, then two shell loops
  reading the status file at priority 10 (7895 reads in 30 s) while a node sends 600 packets at
  20 Hz: 600 replies on time, gateway latency max 375 us, 0 misses.

## Rise-rate forecast and early KUNING (`gateway/src/forecast.c`, `gateway/src/gateway_core.c`)

- Each node keeps at most one distance sample per second from the last 90 s of node time. A
  least-squares line through them gives the rise rate in cm/min and its standard error.
- The time to MERAH is (distance - 30 cm) / rise rate. It is sent to the node in every command
  (`rise_cm_min`, `eta_merah_s`) and shown in the gateway log.
- **Early KUNING:** while the measured level is still HIJAU, the gateway raises KUNING (source
  `predictive`) when the water rises at least 1 cm/min, reaches MERAH within 10 min at that rate,
  and the rise is at least 3 standard errors (so noise doesn't trigger it), for 3 decisions in a
  row. It clears after 3 decisions without.
- **MERAH only comes from a measured distance**, never from the forecast.
- Unit tests cover the rate on straight and noisy series, the 90 s window, 32-bit uptime
  wraparound, node reboots, the 10-minute rule, 20 runs of noisy water at 51 cm and 60 cm (no
  early warning), falling water (none), and clearing when the rise stops.
- End to end on QNX (`e2e.sh`, scenario `flood-slow`: 4 cm/min from 80 cm, 3 s readings played
  fast): `HIJAU -> KUNING at 69.6 cm (predictive), rising 4.0 cm/min, MERAH in ~9.9 min`, about
  5 minutes of node time before the water reached 50 cm.

## Host power plan and VM timing

The VM's virtual CPUs are ordinary Windows threads, so Windows can delay them. One run under the
Balanced power plan at night (CPU at 45 % of nominal speed) had one decision take 11.9 ms. With
the High performance plan, `rt_check.sh` measured p50 41 us, p99 133 us, p99.9 165 us, max 315 us,
0 misses of 10 ms in 1200 decisions. This jitter comes from the host, not from QNX; on real
hardware (for example a Raspberry Pi 5 running QNX directly) it would not exist.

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

### With VT-x (Hyper-V off), re-measured 2026-12-09 15:20

VirtualBox log: `HM: HMR3Init: VT-x w/ nested paging and unrestricted guest execution hw support`.
`rt_check.sh`, 1200 decisions at 20 Hz: p50 76 us, p99 313 us, p99.9 528 us, max 554 us,
0 misses of 10 ms (before, in NEM mode: p99 651 us, max 2191 us). A 100 ms sleep measured
100.56 ms (was 104.76 ms in NEM mode).
