# Timing results

Target: QNX 8.0 x86_64 in VirtualBox 7.2 with VT-x (Hyper-V off), 2 vCPUs, 1 GB, on an Intel
Core i7-8665U laptop (Windows 10, High performance power plan). The original measurements below come from
`gateway/test/` on 2026-12-10. The [December 14 repeat](#december-14-repeat) uses a separate
VM and updated build. Raw output is in `docs/results/`.

**Latency** is measured inside `canalguardd`, from the moment `io-sock` received the packet
(`SO_TIMESTAMP` on the monotonic clock, so time waiting in the socket buffer counts) to
`sendto()` returning in the alert thread. The **deadline** is 10 ms; a slower decision is a miss.

## December 10 summary

| Test | Decisions | p50 | p99 | max | Deadline misses |
|---|---|---|---|---|---|
| No load, simulated node at 20 Hz (`rt_check.sh`) | 1200 | 165 us | 359 us | 1336 us | 0 |
| All scenarios (`e2e.sh`) | 952 | 158 us | 347 us | 1109 us | 0 |
| CPU load on both vCPUs, real-time priorities (`stress.sh`, 5 runs) | 3000 | 211-322 us | 279-622 us | 307 us - 30.5 ms | 1 |
| CPU load, priorities off (`canalguardd -N`) | 0 of 600 answered on time, per run | | | 30 s | all |
| Two status readers at priority 10 (`resmgr_check.sh`) | 600 | 178 us | 280 us | 432 us | 0 |
| Cloud uploader stalled, killed, restarted (`cloud_check.sh`) | 600 | 192 us | 374 us | 470 us | 0 |
| Real ESP32 node over WiFi, cg-cloud uploading (`real-node.txt`) | 100 | 280 us | 909 us | 952 us | 0 |

## Decisions under load (`stress.sh`)

A simulated sensor node sends 20 packets/s for 30 s (600 packets) and expects each reply within
40 ms. `cg-hog` runs busy SCHED_FIFO 15 threads on both vCPUs for those 30 s: everything below
priority 15 gets no CPU at all (shells, sshd, the gateway's own report thread).

| Run | Replies within 40 ms | Gateway latency p50 / p99 / max | Deadline misses |
|---|---|---|---|
| Real-time priorities, no load | 600 / 600 | 223 us / 451 us / 591 us | 0 |
| Real-time priorities, CPU load | 600 / 600 | 322 us / 622 us / **30.5 ms** | **1** |
| Priorities off (`-N`), CPU load | 0 / 600 | 30.0 s (2 packets handled after the load ended) | 2 of 2 |
| Repeated 4 more times: real-time priorities, CPU load | 600 / 600 each | max 560, 307, 398, 385 us | 0 |
| Repeated 4 more times: priorities off, CPU load | 0 / 600 each | 30.0 s | all |

With priorities off, `canalguardd` runs at priority 10 like any ordinary program and gets no CPU
until the load stops; the few packets still in the socket buffer are answered 30 s late.

**The one miss.** In the first run under load, one of 600 decisions took 30.5 ms. The
gateway's own part of that decision (the `decision_us` in the reply) was at most 1.2 ms, and
the longest socket-buffer wait was 1.2 ms, so the time went into `sendto()`, which hands the
packet to `io-sock` (priority 21, above the load). The same test then passed four times in a
row with a worst case of 560 us. We think Windows took a virtual CPU away for about two of its
15.6 ms scheduler ticks; this can't be confirmed from inside the VM. In all, 2999 of 3000
decisions under load met the deadline. `docs/results/stress.txt` is the run with the miss,
`docs/results/stress-repeat.txt` the four repeats.

## Real sensor node under load (`docs/results/real-node-cpu-load.txt`)

The ESP32 node sends a reading every 3 s over WiFi. Same 30 s CPU load on the QNX VM:

| Gateway | Node readings answered during the load | Node mode |
|---|---|---|
| Real-time priorities | 10 of 10, decided in 155-179 us, round trip 7-37 ms over WiFi | GATEWAY the whole time |
| Priorities off (`-N`) | 0 of 9 | FALLBACK after 10 s: the node uses its own thresholds |

The 3-color display kept working in both cases: in the second case the node's own thresholds took
over, as designed.

## Status readers (`resmgr_check.sh`)

Two shell loops at priority 10 opened and read `/dev/canalguard/status` 7547 times while a
simulated node sent 600 packets at 20 Hz. Every request is a QNX message served by `cg-resmgr`
at the reader's priority, so the readers never delayed the alert thread: 600 replies within
40 ms, p99 280 us, max 432 us, 0 misses.

## Cloud uploader faults (`cloud_check.sh`)

`cg-cloud` read the gateway's state through `devctl()` once a second while a simulated node sent
600 packets at 20 Hz. During the run it was stalled for 10 s per upload (SIGUSR1), killed with
`slay`, and started again. The gateway answered all 600 packets within 40 ms (p99 374 us,
max 470 us, 0 misses), and the restarted `cg-cloud` picked up the gateway's state again.

## Without load (`rt_check.sh`)

1200 decisions at 20 Hz (60 s): latency p50 165 us, p99 359 us, p99.9 484 us, max 1336 us,
0 misses. `pidin` shows the alert thread at `50f` (SCHED_FIFO 50, RECEIVE-blocked on its channel)
and the receive thread at `40f` (REPLY-blocked on `io-sock`).

## Real sensor node (`docs/results/real-node.txt`)

The ESP32 node on the home WiFi, the gateway VM bridged to the same WiFi, `cg-cloud` uploading
every 3 s. Gateway counters reset, then 300 s (100 readings):

| Measured by | Result |
|---|---|
| Gateway (`/dev/canalguard/stats`) | 100 decisions, latency p50 280 us, p99 909 us, max 952 us, 0 misses |
| Node (serial log) | 100 of 100 readings answered; decision time in the reply 127-874 us (median 186 us); round trip over WiFi 6-44 ms (median 11 ms) |
| `cg-cloud` | a PUT to Firebase for every new reading, 0.02-0.03 s each; history POST every 60 s |

These latencies are higher than in the simulated tests above, where packets come from inside
the VM 20 times a second. Our guess is that the idle virtual CPUs take longer to wake up for
one packet every 3 s; we haven't measured that separately.

## What the numbers depend on

- **The VM.** The virtual CPUs are Windows threads. Windows can delay them, which shows up as
  occasional multi-millisecond decisions: 30.5 ms once under load (above), 6.1 ms once in an
  earlier run, and 11.9 ms once under the Balanced power plan at night with the CPU at 45 % of
  its nominal speed. On hardware running QNX directly (for example a Raspberry Pi 5) this host
  jitter would not exist.
- **`io-sock` priority.** Incoming packets are processed by `io-sock` (priority 21) before the
  gateway sees them. `cg-hog` refuses to run at or above that priority: such a load would stop
  all networking, and no priority inside the gateway could help.
- **WiFi.** Round trips seen by the real node (7-40 ms) are mostly WiFi; the gateway's part is
  under 1 ms. The home WiFi also drops the ESP32's packets for several seconds now and then
  (pings from the PC to the ESP32 are lost at the same moments); the node then switches to
  FALLBACK after 10 s, as designed.

## December 14 repeat

The [guest transcript](results/target-20261214.txt) covers the updated gateway at `05b055d`.
QNX 8.0.0 x86_64 ran on two VirtualBox CPUs with 1 GB of RAM and an internal network.
The simulator used loopback UDP 5105. Tests used `/dev/canalguard-test` and a dry-run
uploader. No physical sensor, public network, Firebase account or SSH connection was required.
The transcript comes from the guest serial console. Trailing spaces were trimmed and a separate
recorder extension test was omitted at the marked line.

All 287 checks passed. The initial accelerated rise produced 276 replies with no timeouts,
predictive yellow at 69.6 cm and threshold red at 30.0 cm. Each three-second sensor step took
100 ms in the replay. The early warning lead of 294 seconds is in simulated time.

| Test | Observation |
|---|---|
| `e2e.sh` | 952 decisions, 0 internal misses |
| `rt_check.sh` | 1,200 decisions, p99 401 µs, peak 1,466 µs, 0 misses. FIFO priorities 50 and 40 confirmed. |
| `resmgr_check.sh` | Two readers made 10,029 reads. All 600 replies arrived within 40 ms. |
| `cloud_check.sh` | 600 timely replies through an uploader stall, kill and restart. The dry-run payload preserved sensor validity flags. |
| `stress.sh`, idle | 600 timely replies, peak internal latency 552 µs |
| `stress.sh`, loaded with FIFO 50 and 40 | 600 timely replies, p99 364 µs, peak 850 µs, 0 internal misses |
| `stress.sh`, loaded at priority 10 | 600 simulator timeouts. Only two decisions completed before shutdown and both missed 10 ms. |

For the last three rows run `on -p 30f sh stress.sh` on an isolated test target as in
[the tutorial](TUTORIAL.md). The simulator sends 20 packets per second. A FIFO 15 worker
occupies each CPU in each loaded phase. Node 23's `FAIL flood` line records the expected
priority-10 starvation. The script passes that control only after checking the load and
the complete simulator count. A simulator timeout can mean a late or missing reply.
This is one new trial. The five December 10 trials and their single internal deadline miss
remain in the original summary.
