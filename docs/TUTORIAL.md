# Building a real-time flood alert gateway with QNX 8.0

**Lab question** • If two CPU workers outrank the shell, can a water-level packet still get a reply within 40 ms?

Run the same C program twice, changing the scheduling policy of the receive and alert threads. Inspect the result from a second process over QNX message passing. Budget about 15 minutes once a QNX 8.0 VM and SDP are working. No ESP32, Flutter, cloud credentials or internet connection on the target are needed.

[Inspect the implementation](../gateway/src/canalguardd.c) · [Dec 10 raw measurements](results/stress.txt) · [Full measurement notes](TIMING.md)

## 1. Prepare a disposable lab VM

Use a Windows PowerShell terminal, Git, Windows OpenSSH, Python 3.10+, a licensed [QNX SDP 8.0](https://qnx.software/en/developers/get-started/qnx-everywhere) and VirtualBox 7.2 with hardware virtualization enabled. The example uses x86_64, two virtual CPUs and 1 GB RAM. In VirtualBox Network Manager create a host-only network with DHCP enabled. Use a trusted network, as the image helper can attach a second interface to Wi-Fi. The VM uses key-only root access for scheduling and resource management.

```powershell
git clone https://github.com/aarz24/canalguard-qnx-gateway.git
Set-Location canalguard-qnx-gateway
. .\gateway\scripts\qnx-env.ps1 -QnxBase D:\qnx800
make -C gateway qnx
python tools/lab.py --check
```

The makefile selects `qcc -Vgcc_ntox86_64`. The check fingerprints five x86-64 ELF executables and five shell scripts. It tests packaging only. If you use another SDK location, pass it above.

For a **new** VM, create the SSH key once. Keep any existing key. Do not overwrite or publish it. If VirtualBox already has a VM named `canalguard`, use its original workspace and matching key, or use another host. The helper can discard saved state on start, so resume a saved VM in VirtualBox first. Avoid `-Run` on an existing installation as that rebuilds the disk.

```powershell
if (!(Test-Path "$env:USERPROFILE\.ssh\canalguard_qnx_ed25519")) {
  ssh-keygen -t ed25519 -f "$env:USERPROFILE\.ssh\canalguard_qnx_ed25519" -C canalguard-qnx-vm
}
.\gateway\scripts\build-vm.ps1 -Start
ssh -F vm/ssh_config canalguard-vm "uname -a; pidin -p io-sock"
```

Check for QNX 8.0.0, x86_64 and network threads above priority 15. The reference target reported 21. For a passphrase-protected key, load it in your SSH agent before the helper performs its batch connection. If DHCP changed, run `.\gateway\scripts\vm-ssh-config.ps1` on the host.

## 2. Send the first flood

```powershell
python tools/lab.py
ssh -F vm/ssh_config canalguard-vm
```

The runner prints a **target directory** under `/tmp/cg-lab-…`, copies only the five programs and test scripts, and saves local results in `gateway/build/lab/<run>`. It runs unit, end-to-end, real-time, status-reader and dry-run cloud tests sequentially. On the VM, `cd` into that printed directory. Do not use the physical node's port 5005.

```sh
./canalguardd -p 5105 -r /dev/canalguard-test > lab.log 2>&1 &
gw=$!
sleep 1
kill -0 "$gw" && pidin -p canalguardd
```

Find that PID's `50f` and `40f` entries. In [the reference run](results/rt_check.txt) the alert thread was blocked in RECEIVE at 50 and the receiver was waiting on the network at 40. A blocked thread consumes no CPU. The receiver validates a packet and posts a pulse to wake the alert thread.

```sh
./cg-sim -p 5105 -n 9 -s flood-slow -w 3000 -t 150 -e 0,1,2 -a 50
cat /dev/canalguard-test/status
cat /dev/canalguard-test/stats
```

This compresses three seconds of sensor time into 150 ms. Decreasing distance means rising water. With a simulated rise of 4 cm/min the [recorded test](results/e2e.txt) first warned at **69.6 cm**. That is (69.6 − 50) / 4 = 4.9 simulated minutes before the simple yellow threshold. Prediction can raise yellow. Only a measured threshold triggers red. The physical three-second sampling interval and smoothing are separate from gateway latency.

## 3. Read through a QNX resource manager

```sh
echo reset > /dev/canalguard-test/ctl
cat /dev/canalguard-test/stats
./cg-sim -p 5105 -n 10 -s steady &
sim=$!
sleep 1
./cg-cloud -d -1 -n 10 -s /dev/canalguard-test/status
wait "$sim"
kill "$gw"
wait "$gw"
```

Expect cleared counters after reset, then a dry-run payload for node 10. The JSON read calls [cg_read](../gateway/src/resmgr.c). The uploader uses `devctl(DCMD_CANALGUARD_STATUS)` to read a binary snapshot from the same resource manager. Its work runs at the client's inherited priority. The private alert channel uses `_NTO_CHF_FIXED_PRIORITY` so a pulse from the lower-priority receiver cannot lower the alert thread's priority. Check that the manual server has stopped before the next step.

## 4. Change one variable

Only run this on a dedicated lab VM. Two busy workers at FIFO 15 can make SSH appear frozen for about 31 seconds per loaded trial. The load is time-limited. Return to PowerShell with `exit` and run:

```powershell
python tools/lab.py --stress 1
```

The wrapper runs the earlier checks and invokes `on -p 30f sh stress.sh` on QNX. The controller and simulated sender stay above the load. The test launches the server at 10 in both cases. With real-time scheduling it raises the alert and receive threads to 50 and 40. With `-N` they stay at 10. The [load generator](../gateway/src/cg_hog.c) checks the network priority first.

| Read the output | Meaning |
|---|---|
| Node 21 | Baseline with no CPU load |
| Node 22 | FIFO 40/50 under load |
| Node 23 | Same load, priorities disabled |
| `replies` | Responses received within the simulator's 40 ms budget |
| `misses` | Decisions exceeding 10 ms from socket arrival to send completion |

A node 23 simulator failure is expected when the lower-priority gateway stalls. Inspect the final summary separately. If only two packets survive a backlog, two internal misses do **not** account for the other 598 timeouts. The Dec 10 loaded run returned all 600 replies but failed its internal criterion once at 30.549 ms. Four repeats had no misses. Keep failed runs and note CPU, power plan and VM conditions. Reproduce all five with `--stress 5`. This controlled starvation test makes no comparison with other operating systems.

## Troubleshooting and extension

- No `50f` entry? Check the PID, root privileges and `lab.log`. A live instance and a test instance can share a process name.
- Busy port or status path? Finish the previous test and stop only its recorded PID. Test scripts share 5105, so do not run two labs in parallel.
- No valid forecast? Check the simulator's node-time option. The estimator needs at least 15 seconds of node history.
- To investigate a miss, compare the socket-buffer wait, reported decision time and send completion. A VM may be descheduled by its host. These counters alone cannot establish the cause.

**Try it yourself** • Change the simulator to `-s noisy` in a new manual run. Inspect `stats` and the transitions in `lab.log`. Explain why hysteresis limits repeated changes near 50 cm, and why a quiet reader should not take time away from an alert.
