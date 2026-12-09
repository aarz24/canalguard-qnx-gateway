# CanalGuard QNX Gateway

A real-time flood-alert gateway for the CanalGuard canal monitor, running on QNX 8.0.
An ESP32 sensor node sends water-level telemetry over UDP. The gateway decides the alert
level on high-priority QNX threads and sends it back to the node, which drives a 3-color
flood display. Cloud uploads will run in a separate low-priority process, so a slow network
can't delay an alarm.

> Work in progress for the QNX Global Hackathon (December 2026). Build and run steps,
> the QNX APIs used, and timing results are added here as each part lands.
> See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the design, the target environment
> and the measured results.

| | |
|---|---|
| QNX version | QNX SDP 8.0 (`uname`: QNX 8.0.0, x86_64) |
| Target | x86_64 VirtualBox 7.2 VM built with `mkqnximage --type=vbox` |
| Toolchain | `qcc` from QNX SDP 8.0 (GCC 12.2.0, `gcc_ntox86_64`) |

## Layout

- `proto/`: UDP wire format shared by the ESP32 firmware and the gateway
- `gateway/src/`: `canalguardd` (gateway), `cg-sim` (simulated sensor node), alert logic,
  latency histogram, lock-free ring
- `gateway/test/`: unit tests (host and QNX), `e2e.sh` and `rt_check.sh` (run on the target)
- `gateway/scripts/`: PowerShell helpers to build and run the VM, deploy, and run commands on it
- `tools/cg_probe.py`: sends telemetry from any PC and prints the gateway's replies

## Where QNX APIs are used

| File | QNX-specific APIs |
|---|---|
| `gateway/src/canalguardd.c` | `ChannelCreate(_NTO_CHF_FIXED_PRIORITY \| _NTO_CHF_PRIVATE)`, `ConnectAttach(..., _NTO_SIDE_CHANNEL, ...)`, `MsgSendPulse()`, `MsgReceivePulse()`, `timer_create()` with `SIGEV_PULSE_INIT`, `ClockCycles()` with `SYSPAGE_ENTRY(qtime)->cycles_per_sec`, `SchedGet()` (`sched_curpriority`), `SCHED_FIFO` thread priorities, `PTHREAD_PRIO_INHERIT` mutex, `mlockall()`, `pthread_setname_np()`, `SO_TIMESTAMP` with `SO_TS_CLOCK = SO_TS_MONOTONIC` (io-sock arrival times) |
| `gateway/src/resmgr.c` | Resource manager for `/dev/canalguard`: `dispatch_create()`, `resmgr_attach()`, `iofunc_*` defaults with a custom OCB (`iofunc_funcs_t`), `io_read`/`io_write`/`io_devctl` handlers, `resmgr_msgread()`, `_RESMGR_PTR()`, `__DIOF()` devctl command |
| `gateway/src/cg_hog.c` | `ThreadCtl(_NTO_TCTL_RUNMASK)` to pin load threads to CPUs, `_syspage_ptr->num_cpu` |
| `gateway/test/*.sh` | Run on the target: `pidin` priority checks, `on -p 30f` / `on -p 10r` priorities, `/dev/canalguard` reads and writes |
| `gateway/scripts/build-vm.ps1` | `mkqnximage --type=vbox` target image |

## Build and run (Windows host)

Requirements: QNX SDP 8.0 (here in `D:\qnx800`), VirtualBox 7.2, Windows OpenSSH, Python 3.

```powershell
# One-time: SSH key the VM image will trust for root
ssh-keygen -t ed25519 -f $env:USERPROFILE\.ssh\canalguard_qnx_ed25519 -C canalguard-qnx-vm

. .\gateway\scripts\qnx-env.ps1            # QNX build environment (qcc, make, mkqnximage)
make -C gateway qnx                        # cross-compile for QNX 8.0 x86_64
.\gateway\scripts\build-vm.ps1 -Start      # build the image if needed, bridge NIC 2 to WiFi, boot headless
.\gateway\scripts\deploy.ps1 -E2E          # copy binaries to /data/canalguard and run e2e.sh
ssh -F vm/ssh_config canalguard-vm sh /data/canalguard/rt_check.sh
```

Try it from the PC once `canalguardd` is running on the VM:

```powershell
python tools\cg_probe.py <vm-ip> --distance 80 45 28 60
```

## Unit tests on the build machine

The alert logic, wire format, latency histogram and ring buffer are plain C, so their tests
also run on Windows or Linux with any GCC:

```sh
make -C gateway host-test
```

## License

MIT, see [LICENSE](LICENSE).
