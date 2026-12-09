# CanalGuard QNX Gateway

A real-time flood-alert gateway for the CanalGuard canal monitor, running on QNX 8.0.

An ESP32 sensor node measures the water in a canal and sends telemetry over UDP every 3 s.
The gateway decides the alert level (HIJAU / KUNING / MERAH: green / yellow / red) on
real-time QNX threads, forecasts the time until the water reaches MERAH, and replies within
a millisecond. The node shows the level on a 3-color flood display. A separate low-priority
process uploads everything to Firebase for the CanalGuard app, so a slow or dead network can't
delay an alarm. If the gateway goes away, the node falls back to its own thresholds within
10 s and keeps the display working.

**AI advises, QNX decides:** the app's Gemini analysis gets the gateway's decision as context
and can never show a lower risk than the gateway decided.

| | |
|---|---|
| QNX version | QNX SDP 8.0 (`uname`: QNX 8.0.0, x86_64) |
| Target | x86_64 VirtualBox 7.2 VM built with `mkqnximage --type=vbox` (VT-x), bridged to WiFi |
| Toolchain | `qcc` from QNX SDP 8.0 (GCC 12.2.0, `gcc_ntox86_64`), on a Windows 10 host |
| Category | Robotics & Medical (real-time, safety-critical alerting) |

## Results at a glance

Measured on the target; details in [docs/TIMING.md](docs/TIMING.md), raw output in
[docs/results/](docs/results/). Latency counts from the moment `io-sock` received the packet to
`sendto()` returning; the deadline is 10 ms.

| Test | Result |
|---|---|
| Real ESP32 node over WiFi, 300 s | 100 of 100 readings answered; latency p50 280 us, p99 909 us; 0 misses |
| Both vCPUs saturated by a SCHED_FIFO 15 load, 5 runs | 2999 of 3000 decisions within 10 ms (one 30.5 ms outlier, most likely the Windows host) |
| Same load, real-time priorities off | 0 of 600 answered in time, every run |
| `cg-cloud` stalled 10 s, killed, restarted | 600 of 600 answered within 40 ms, max 470 us |
| `/dev/canalguard/status` read 7547 times at priority 10 | 600 of 600 answered, max 432 us |
| Water rising 4 cm/min from 80 cm (simulated) | early KUNING at 69.6 cm, about 5 minutes before the 50 cm threshold |

## How it works

```
ESP32 sensor node --UDP telemetry--> canalguardd on QNX 8.0 ---devctl()---> cg-cloud --HTTPS--> Firebase --> app
       ^    |                          cg-rx    FIFO 40: receive, check CRC     priority 10
       |    |                          cg-alert FIFO 50: decide, reply
       |    +--ESP-NOW--> 3-color      /dev/canalguard resource manager
       +---- UDP command ------------- (level, source, rise rate, ETA)
```

| Part | Scheduling | Priority |
|---|---|---|
| `cg-alert` thread: decisions and replies | SCHED_FIFO | 50 |
| `cg-rx` thread: packet input and validation | SCHED_FIFO | 40 |
| `io-sock` network stack | round-robin | 21 (QNX default) |
| `cg-resmgr` thread: `/dev/canalguard` | inherits the client's | e.g. 10 for `cat` |
| `cg-report` thread, `cg-cloud`, shells | round-robin | 10 |

The design, the forecast, the fallback rules and the network setup are described in
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Where QNX APIs are used

| File | QNX-specific APIs |
|---|---|
| `gateway/src/canalguardd.c` | `ChannelCreate(_NTO_CHF_FIXED_PRIORITY \| _NTO_CHF_PRIVATE)`, `ConnectAttach(..., _NTO_SIDE_CHANNEL, ...)`, `MsgSendPulse()`, `MsgReceivePulse()`, `timer_create()` with `SIGEV_PULSE_INIT`, `ClockCycles()` with `SYSPAGE_ENTRY(qtime)->cycles_per_sec`, `SchedGet()` (`sched_curpriority`), `SCHED_FIFO` thread priorities, `PTHREAD_PRIO_INHERIT` mutex, `mlockall()`, `pthread_setname_np()`, `SO_TIMESTAMP` with `SO_TS_CLOCK = SO_TS_MONOTONIC` (io-sock arrival times) |
| `gateway/src/resmgr.c` | Resource manager for `/dev/canalguard`: `dispatch_create()`, `resmgr_attach()`, `iofunc_*` defaults with a custom OCB (`iofunc_funcs_t`), `io_read`/`io_write`/`io_devctl` handlers, `resmgr_msgread()`, `_RESMGR_PTR()`, `__DIOF()` devctl command |
| `gateway/src/cg_cloud.c` | `devctl(DCMD_CANALGUARD_STATUS)` on `/dev/canalguard/status` (a QNX message to the gateway's resource manager, served at the uploader's priority); libcurl and OpenSSL from QNX SDP 8.0 (`-lcurl`) |
| `gateway/src/cg_hog.c` | `ThreadCtl(_NTO_TCTL_RUNMASK)` to pin load threads to CPUs, `_syspage_ptr->num_cpu` |
| `gateway/test/*.sh` | Run on the target: `pidin` priority checks, `on -p 30f` / `on -p 10r` priorities, `slay` and signals for fault injection, `/dev/canalguard` reads and writes |
| `gateway/scripts/build-vm.ps1` | `mkqnximage --type=vbox` target image: root as the only user, SSH key login only (`--users`, `--ssh-ident`) |
| `gateway/vm/post_start.custom` | mkqnximage startup snippet: starts `canalguardd` and the `cg-cloud` restart loop at boot |

## What is new

CanalGuard existed before the hackathon as an ESP32 sensor node, a 3-color display node and a
Flutter app connected through Firebase. In that version the node decided alerts by itself and
uploaded to Firebase in the same loop, so a slow upload delayed its next alert decision.

Everything in this repository was written during the hackathon (first commit 2026-12-09):
the QNX gateway, the wire protocol, `cg-cloud`, the simulator, load and test tools, the VM image
scripts, and the sensor-node firmware v2. The firmware keeps v1's sensor-reading code and adds
the gateway link, the fallback, the upload handoff and the background WiFi reconnect. The app's
gateway card and the Gemini changes are new too; copies are in [app/](app/). The display node
firmware is unchanged.

## Layout

- `proto/`: UDP wire format shared by the ESP32 firmware and the gateway
- `gateway/src/`: `canalguardd` (gateway), `cg-cloud` (Firebase uploader), `cg-sim` (simulated
  sensor node), `cg-hog` (CPU load for tests), alert logic, rise-rate forecast, latency
  histogram, lock-free ring, `/dev/canalguard` resource manager
- `gateway/test/`: unit tests (host and QNX) and target scripts: `rt_check.sh`, `e2e.sh`,
  `stress.sh`, `resmgr_check.sh`, `cloud_check.sh`
- `gateway/scripts/`: PowerShell helpers to build and run the VM, deploy, and run the demo
- `gateway/vm/`: mkqnximage snippet for the boot-time start
- `firmware/sensor_node/`: ESP32 sensor-node firmware v2 (PlatformIO)
- `app/`: the CanalGuard app's gateway card (Flutter), copied from the app repository
- `tools/cg_probe.py`: sends telemetry from any PC and prints the gateway's replies

## Build and run (Windows host)

Requirements: QNX SDP 8.0 (here in `D:\qnx800`), VirtualBox 7.2, Windows OpenSSH, Python 3,
and PlatformIO for the ESP32 firmware.

```powershell
# One-time: SSH key the VM image will trust for root
ssh-keygen -t ed25519 -f $env:USERPROFILE\.ssh\canalguard_qnx_ed25519 -C canalguard-qnx-vm

. .\gateway\scripts\qnx-env.ps1            # QNX build environment (qcc, make, mkqnximage)
make -C gateway qnx                        # cross-compile for QNX 8.0 x86_64
.\gateway\scripts\build-vm.ps1 -Start      # build the image if needed, bridge NIC 2 to WiFi, boot headless
.\gateway\scripts\get-cacert.ps1           # Mozilla CA bundle for cg-cloud (checked against its SHA-256)
copy gateway\cloud.conf.example gateway\cloud.conf   # then set firebase_url
.\gateway\scripts\deploy.ps1 -E2E          # copy to /data/canalguard, start, run e2e.sh
ssh -F vm/ssh_config canalguard-vm sh /data/canalguard/rt_check.sh
```

After a deploy, the VM starts the gateway and the uploader by itself at every boot (logs in
`/tmp/gw.log` and `/tmp/cloud.log`). `deploy.ps1` restarts them with the new binaries. For the
four-window demo view (gateway in the foreground, sensor node log, cloud log, QNX shell):

```powershell
.\gateway\scripts\demo.ps1 -Port COM7
```

Without the ESP32, `cg-sim` on the VM or `tools\cg_probe.py` on the PC can play a sensor node:

```powershell
ssh -F vm/ssh_config canalguard-vm "cd /data/canalguard && ./cg-sim -n 9 -s flood-slow -w 3000 -t 50"
python tools\cg_probe.py <vm-ip> --distance 80 45 28 60
```

Sensor node: copy `firmware/sensor_node/include/secrets.h.example` to `secrets.h`, fill it in,
then run `.\firmware\sensor_node\flash.ps1 -Port COM7` (`-SlowCloudDemo` flashes the "before"
demo build). The router must let the ESP32 and the PC reach each other (see the network notes
in ARCHITECTURE.md).

## Tests

- **Host:** the alert logic, forecast, wire format, latency histogram, ring buffer and status
  formatting are plain C; `make -C gateway host-test` runs 253 checks with any GCC.
- **QNX:** the same checks as `/data/canalguard/cg_tests`, plus the target scripts in
  `gateway/test/` (they use UDP port 5105 and `/dev/canalguard-test`, so they can run next to
  the live gateway).

## Known limitations

- **Open database rules.** The CanalGuard app's Firebase Realtime Database allows public reads
  and writes on `weather_station` and `weather_history` (unchanged from the original app), so
  anyone with the URL can write readings.
- **Unauthenticated UDP.** CRC-32 catches corrupted packets, not forged ones. A device on the
  same WiFi could send fake telemetry or commands. A fake command could raise a false alarm,
  but not lower what the display shows: the node's own thresholds are a floor.
- **VM, not hardware.** The gateway runs in VirtualBox on a Windows laptop. Windows can delay
  the VM's virtual CPUs, which shows up as rare multi-millisecond decisions (see TIMING.md).
- **The gateway runs as root.** It needs real-time priorities, locked memory and a `/dev` path,
  and doesn't drop privileges after setup yet.
- **One real node.** The end-to-end test uses 8 simulated node IDs in one gateway run (the node
  table holds 8, `MAX_NODES`), but only one real node was built.
- **The 3-color flip display is a prototype.**

## License

MIT, see [LICENSE](LICENSE). Third-party components are listed in [NOTICE.md](NOTICE.md).
