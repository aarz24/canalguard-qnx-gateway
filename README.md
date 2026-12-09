# CanalGuard QNX Gateway

A real-time flood-alert gateway for the CanalGuard canal monitor, running on QNX 8.0.
An ESP32 sensor node sends water-level telemetry over UDP. The gateway decides the alert
level on high-priority QNX threads and sends it back to the node, which drives a 3-color
flood display. Cloud uploads run in a separate low-priority process (`cg-cloud`), so a slow
network can't delay an alarm. If the gateway goes away, the node falls back to its own
thresholds and keeps the display working.

> Work in progress for the QNX Global Hackathon (December 2026).
> [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) describes the design and the target
> environment; [docs/TIMING.md](docs/TIMING.md) has the measured results.

| | |
|---|---|
| QNX version | QNX SDP 8.0 (`uname`: QNX 8.0.0, x86_64) |
| Target | x86_64 VirtualBox 7.2 VM built with `mkqnximage --type=vbox` |
| Toolchain | `qcc` from QNX SDP 8.0 (GCC 12.2.0, `gcc_ntox86_64`) |

## Layout

- `proto/`: UDP wire format shared by the ESP32 firmware and the gateway
- `gateway/src/`: `canalguardd` (gateway), `cg-cloud` (Firebase uploader), `cg-sim` (simulated
  sensor node), `cg-hog` (CPU load for tests), alert logic, rise-rate forecast, latency
  histogram, lock-free ring, `/dev/canalguard` resource manager
- `gateway/test/`: unit tests (host and QNX) and target scripts: `rt_check.sh`, `e2e.sh`,
  `stress.sh`, `resmgr_check.sh`, `cloud_check.sh`
- `gateway/scripts/`: PowerShell helpers to build and run the VM, deploy, and run the demo
- `firmware/sensor_node/`: ESP32 sensor-node firmware v2 (PlatformIO)
- `tools/cg_probe.py`: sends telemetry from any PC and prints the gateway's replies

## Where QNX APIs are used

| File | QNX-specific APIs |
|---|---|
| `gateway/src/canalguardd.c` | `ChannelCreate(_NTO_CHF_FIXED_PRIORITY \| _NTO_CHF_PRIVATE)`, `ConnectAttach(..., _NTO_SIDE_CHANNEL, ...)`, `MsgSendPulse()`, `MsgReceivePulse()`, `timer_create()` with `SIGEV_PULSE_INIT`, `ClockCycles()` with `SYSPAGE_ENTRY(qtime)->cycles_per_sec`, `SchedGet()` (`sched_curpriority`), `SCHED_FIFO` thread priorities, `PTHREAD_PRIO_INHERIT` mutex, `mlockall()`, `pthread_setname_np()`, `SO_TIMESTAMP` with `SO_TS_CLOCK = SO_TS_MONOTONIC` (io-sock arrival times) |
| `gateway/src/resmgr.c` | Resource manager for `/dev/canalguard`: `dispatch_create()`, `resmgr_attach()`, `iofunc_*` defaults with a custom OCB (`iofunc_funcs_t`), `io_read`/`io_write`/`io_devctl` handlers, `resmgr_msgread()`, `_RESMGR_PTR()`, `__DIOF()` devctl command |
| `gateway/src/cg_cloud.c` | `devctl(DCMD_CANALGUARD_STATUS)` on `/dev/canalguard/status` (a QNX message to the gateway's resource manager, served at the uploader's priority); libcurl and OpenSSL from QNX SDP 8.0 (`-lcurl`) |
| `gateway/src/cg_hog.c` | `ThreadCtl(_NTO_TCTL_RUNMASK)` to pin load threads to CPUs, `_syspage_ptr->num_cpu` |
| `gateway/test/*.sh` | Run on the target: `pidin` priority checks, `on -p 30f` / `on -p 10r` priorities, `slay` and signals for fault injection, `/dev/canalguard` reads and writes |
| `gateway/scripts/build-vm.ps1` | `mkqnximage --type=vbox` target image |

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
.\gateway\scripts\deploy.ps1 -E2E          # copy binaries and config to /data/canalguard, run e2e.sh
ssh -F vm/ssh_config canalguard-vm sh /data/canalguard/rt_check.sh
```

Run the gateway and the uploader in the background on the VM, or open the four-window demo view:

```powershell
ssh -F vm/ssh_config canalguard-vm "sh /data/canalguard/gw-bg.sh start; sh /data/canalguard/cloud-bg.sh start"
.\gateway\scripts\demo.ps1 -Port COM7      # gateway, sensor node log, cloud log, QNX shell
```

Try it from the PC once `canalguardd` is running on the VM:

```powershell
python tools\cg_probe.py <vm-ip> --distance 80 45 28 60
```

Sensor node: copy `firmware/sensor_node/include/secrets.h.example` to `secrets.h`, fill it in,
then `pio run -t upload` in `firmware/sensor_node`.

## Unit tests on the build machine

The alert logic, forecast, wire format, latency histogram, ring buffer and status formatting
are plain C, so their tests also run on Windows or Linux with any GCC:

```sh
make -C gateway host-test
```

## Known limitations

- **Open database rules.** The CanalGuard app's Firebase Realtime Database allows public reads
  and writes on `weather_station` and `weather_history` (unchanged from the original app), so
  anyone with the URL can write readings.
- **Unauthenticated UDP.** CRC-32 catches corrupted packets, not forged ones. A device on the
  same WiFi could send fake telemetry or commands. A fake command could raise a false alarm,
  but not lower what the display shows: the node's own thresholds are a floor.
- **VM, not hardware.** The gateway runs in VirtualBox on a Windows laptop. Windows can delay
  the VM's virtual CPUs, which shows up as rare multi-millisecond decisions (see TIMING.md).
- **Demo image logins.** The `mkqnximage` test image has password logins for its test users.
- **One node.** Tested with one real node and up to 8 simulated ones (`MAX_NODES`).
- **The 3-color flip display is a prototype.**

## License

MIT, see [LICENSE](LICENSE). Third-party components are listed in [NOTICE.md](NOTICE.md).
