# Timing results

Target: QNX 8.0 x86_64 in VirtualBox 7.2 with VT-x (Hyper-V off), 2 vCPUs, 1 GB, on an Intel
Core i7-8665U laptop (Windows 10, High performance power plan). All numbers come from the
scripts in `gateway/test/`, run on the target. Raw output is in `docs/results/`.

**Latency** is measured inside `canalguardd`, from the moment `io-sock` received the packet
(`SO_TIMESTAMP` on the monotonic clock, so time waiting in the socket buffer counts) to
`sendto()` returning in the alert thread. The **deadline** is 10 ms; a slower decision is a miss.

## Decisions under load (`stress.sh`)

A simulated sensor node sends 20 packets/s for 30 s (600 packets) and expects each reply within
40 ms. `cg-hog` runs busy SCHED_FIFO 15 threads on both vCPUs for those 30 s: everything below
priority 15 gets no CPU at all (shells, sshd, the gateway's own report thread).

| Run | Replies within 40 ms | Gateway latency p50 / p99 / max | Deadline misses |
|---|---|---|---|
| Real-time priorities, no load | 600 / 600 | 186 us / 307 us / 372 us | 0 |
| Real-time priorities, CPU load | 600 / 600 | 205 us / 343 us / 440 us | 0 |
| Priorities off (`-N`), CPU load | 0 / 600 | 30.0 s (2 packets handled after the load ended) | 2 of 2 |

With priorities off, `canalguardd` runs at priority 10 like any ordinary program and gets no CPU
until the load stops; the few packets still in the socket buffer are answered 30 s late.
An earlier run of the same test had one 6.1 ms decision under load (VM jitter, still within the
deadline); docs/results/stress.txt holds the latest run.

## Real sensor node under load (`docs/results/real-node-cpu-load.txt`)

The ESP32 node sends a reading every 3 s over WiFi. Same 30 s CPU load on the QNX VM:

| Gateway | Node readings answered during the load | Node mode |
|---|---|---|
| Real-time priorities | 10 of 10, decided in 155-179 us, round trip 7-37 ms over WiFi | GATEWAY the whole time |
| Priorities off (`-N`) | 0 of 9 | FALLBACK after 10 s: the node uses its own thresholds |

The 3-color display kept working in both cases: in the second case the node's own thresholds took
over, as designed.

## Without load (`rt_check.sh`)

1200 decisions at 20 Hz (60 s): latency p50 154 us, p99 340 us, p99.9 455 us, max 545 us,
0 misses. `pidin` shows the alert thread at `50f` (SCHED_FIFO 50, RECEIVE-blocked on its channel)
and the receive thread at `40f` (REPLY-blocked on `io-sock`).

## What the numbers depend on

- **The VM.** The virtual CPUs are Windows threads. Windows can delay them, which shows up as the
  occasional multi-millisecond decision (6.1 ms once, under load). Under the Balanced
  power plan at night, with the CPU at 45 % of its nominal speed, one decision once took 11.9 ms.
  On hardware running QNX directly (for example a Raspberry Pi 5) this host jitter would not exist.
- **`io-sock` priority.** Incoming packets are processed by `io-sock` (priority 21) before the
  gateway sees them. `cg-hog` refuses to run at or above that priority: such a load would stop
  all networking, and no priority inside the gateway could help.
- **WiFi.** Round trips seen by the real node (7-40 ms) are mostly WiFi; the gateway's part is
  under 1 ms.
