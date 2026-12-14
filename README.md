# CanalGuard • Real-time flood alerts on QNX 8.0

**What happens when the warning has to get through, but the uploader cannot run?**

An ESP32 measures the distance to a canal's surface every three seconds. A QNX gateway can request an early yellow warning while the local threshold is still green. A second ESP32 drives a mechanical three-color display. The physical node keeps its own thresholds as a floor. Cloud uploads run separately from the QNX decision.

[Follow physical packet 25 on ESP32 and QNX](docs/packets.html#packet-25) · [Explore the experiment offline](viewer/index.html) · [Reproduce it on QNX](docs/TUTORIAL.md) · [Inspect the raw logs](docs/results/) · [Architecture](docs/ARCHITECTURE.md)

Download **docs/packets.html** for the physical bench logs or **viewer/index.html** using GitHub's Download raw file button and open it locally. No account, device, network connection or libraries are needed for playback. The viewer is a record of experiments, not a live weather service. Regenerate it with `python viewer/build.py` or verify with `python viewer/build.py --check`.

[![Two scheduling modes compared over five QNX trials](docs/experiment.png)](viewer/index.html)

## The experiment

**Real ESP32, December 14.** [Follow a 19-second link outage, local upload and recovery](docs/PHYSICAL.md) in paired USB and QNX logs. A second run recorded 32 replies to 32 readings and successful QNX cloud writes.

On December 10, 2026, we ran both virtual CPUs under a controlled FIFO 15 load. A QNX simulator sent 600 packets per trial at 20 Hz. We repeated the comparison five times.

| Same gateway and load | Simulator replies within 40 ms |
|---|---:|
| Alert and receiver at FIFO 50 and 40 | **3,000 / 3,000** |
| Both at ordinary priority 10 (`-N`) | **0 / 3,000** |

Separately, **2,999 / 3,000** priority-enabled decisions met our internal 10 ms target. One took 30.549 ms. The cause is unconfirmed. We time from packet arrival at `io-sock` to the return of `sendto()`. Neither metric measures time from a water-level change to mechanical movement.

These December 10 results come from a controlled scheduling experiment on a VM. They predate the uploader and test isolation updates. A physical deployment needs its own timing validation.

**December 14 repeat on the updated build.** In a separate two-vCPU QNX 8.0 guest, 600 of 600 replies arrived within 40 ms with real-time priorities enabled. Zero of 600 arrived in time with them disabled. The enabled run had zero internal deadline misses and a peak of 850 µs. This single new trial uses simulated input and stays separate from the five trials above. [Inspect the guest transcript](docs/results/target-20261214.txt) or [read the test conditions](docs/TIMING.md#december-14-repeat).

| | |
|---|---|
| QNX version | QNX SDP 8.0 (`uname`: QNX 8.0.0, x86_64) |
| Target | x86_64 VirtualBox 7.2 VM built with `mkqnximage --type=vbox` (VT-x), bridged to WiFi |
| Toolchain | `qcc` from QNX SDP 8.0 (GCC 12.2.0, `gcc_ntox86_64`), on a Windows 10 host |
| Category | Robotics & Medical (real-time, safety-critical alerting) |

## Results at a glance

December 10 measurements on the target; details in [docs/TIMING.md](docs/TIMING.md), raw output in
[docs/results/](docs/results/). Latency counts from the moment `io-sock` received the packet to
`sendto()` returning; the deadline is 10 ms.

| Test | Result |
|---|---|
| Real ESP32 node over WiFi, 300 s | 100 of 100 readings answered; latency p50 280 us, p99 909 us; 0 misses |
| Both vCPUs saturated by a SCHED_FIFO 15 load, 5 runs | 2999 of 3000 decisions within 10 ms (one 30.5 ms outlier) |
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

## What changed during the hackathon

The earlier CanalGuard prototype supplied the ESP32 sensor-reading code, three-color display, and Flutter app. The gateway project began in December 2026. This repository includes the new C gateway, wire protocol, cloud uploader, simulator, tests, image scripts, firmware integration, evidence viewer and lab tutorial. Firmware v2 reuses the sensing code and adds gateway commands, fallback and upload handoff. The display firmware is unchanged.

The optional [Flutter companion integration](app/) adds a gateway card and context for Gemini. The native simulation works independently. Generated explanations are advisory and have no path to the actuator. Kiro and OpenAI Codex assisted development, tests and documentation. [Dependencies and acknowledgments](NOTICE.md).

## Reproduce without hardware

Start with the [Windows and VirtualBox lab](docs/TUTORIAL.md). It uses an isolated gateway on **5105** with **/dev/canalguard-test**. The Python probe also uses 5105 and rejects the hardware port. The original on-device scripts and new lab runner should run one at a time. For portable checks use `make -C gateway host-test` with GCC, make and a POSIX shell such as w64devkit.

## Physical setup (optional)

After preparing the VM and building the binaries in the tutorial, provision a private test Firebase instance with restricted access if using cloud features. Omit both the CA download and cloud configuration for local gateway-only use. Never commit configuration, credentials or device footage containing them.

```powershell
.\gateway\scripts\get-cacert.ps1
Copy-Item gateway\cloud.conf.example gateway\cloud.conf  # configure locally before deploying
.\gateway\scripts\deploy.ps1
.\gateway\scripts\demo.ps1 -Port COM7   # substitute the actual sensor port
```

The boot snippet starts the gateway after deployment. Production telemetry uses node 1, UDP 5005 and `/dev/canalguard`. The uploader reads node 1 and ignores other sources by default. `sensor_flags` in the status and cloud payload indicates fresh sensors using [the protocol bitmask](proto/canalguard_proto.h). A missing flag field in older recordings means health is unknown.

Sensor firmware requires PlatformIO. Copy `firmware/sensor_node/include/secrets.h.example` to `secrets.h`, fill in private settings and use `firmware/sensor_node/flash.ps1 -Port COM7` only when ready to replace the device firmware. After ten seconds without gateway replies, the node switches to local operation on a subsequent cycle. The normal build hands fallback HTTPS requests to a separate FreeRTOS task. Each new snapshot replaces any waiting snapshot. Sensor reads and gateway timeouts still contribute to cycle time. See [firmware behavior and diagnostic logs](docs/ARCHITECTURE.md#reading-the-usb-diagnostics).

In the revised firmware, a direct fallback upload includes top-level `sensor_flags`, `node_id`, `node_mode` and `node_level`. A held distance or a default value may still appear when an echo is missing. Check the ultrasonic validity bit before using that reading. Earlier captures without validity flags cannot establish freshness from the number alone.

## Known limitations

- **ESP32 fallback HTTPS.** The prototype's direct uploader uses `setInsecure()`, which skips
  server certificate verification. The QNX uploader verifies the certificate.
- **Open database rules.** The legacy app’s checked-in database rules allow public reads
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
