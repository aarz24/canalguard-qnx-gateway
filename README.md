# CanalGuard QNX Gateway

A real-time flood-alert gateway for the CanalGuard canal monitor, running on QNX 8.0.
An ESP32 sensor node sends water-level telemetry over UDP. The gateway decides the alert
level on the QNX target and sends it back to the node, which drives a 3-color flood
display. Cloud uploads will run in a separate low-priority process, so a slow network
can't delay an alarm.

> Work in progress for the QNX Global Hackathon (December 2026). Build and run steps,
> the QNX APIs used, and timing results are added here as each part lands.
> See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the target environment and results so far.

| | |
|---|---|
| QNX version | QNX SDP 8.0 (`uname`: QNX 8.0.0, x86_64) |
| Target | x86_64 VirtualBox 7.2 VM built with `mkqnximage --type=vbox` |
| Toolchain | `qcc` from QNX SDP 8.0 (GCC 12.2.0, `gcc_ntox86_64`) |

## Layout

- `proto/`: UDP wire format shared by the ESP32 firmware and the gateway
- `gateway/src/`: `canalguardd` (gateway), `cg-sim` (simulated sensor node), alert logic
- `gateway/test/`: unit tests (host and QNX) and `e2e.sh` (end-to-end on the target)
- `gateway/scripts/`: PowerShell helpers to build and run the VM, deploy, and run commands on it
- `tools/cg_probe.py`: sends telemetry from any PC and prints the gateway's replies

## Build and run (Windows host)

Requirements: QNX SDP 8.0 (here in `D:\qnx800`), VirtualBox 7.2, Windows OpenSSH, Python 3.

```powershell
# One-time: SSH key the VM image will trust for root
ssh-keygen -t ed25519 -f $env:USERPROFILE\.ssh\canalguard_qnx_ed25519 -C canalguard-qnx-vm

. .\gateway\scripts\qnx-env.ps1            # QNX build environment (qcc, make, mkqnximage)
make -C gateway qnx                        # cross-compile for QNX 8.0 x86_64
.\gateway\scripts\build-vm.ps1 -Run        # build the QNX image, bridge NIC 2 to WiFi, boot headless
.\gateway\scripts\vm-ssh-config.ps1        # write vm\ssh_config for the VM's current address
.\gateway\scripts\deploy.ps1 -E2E          # copy binaries to /data/canalguard and run e2e.sh
```

Try it from the PC once `canalguardd` is running on the VM:

```powershell
python tools\cg_probe.py <vm-ip> --distance 80 45 28 60
```

## Unit tests on the build machine

The alert logic and wire format are plain C, so their tests also run on Windows or Linux
with any GCC:

```sh
make -C gateway host-test
```

## License

MIT, see [LICENSE](LICENSE).
