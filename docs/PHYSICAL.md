# Following one ESP32 reading through QNX

On December 14, 2026, a physical ESP32 running the normal `esp32dev` firmware sent
node 1 telemetry over Wi-Fi to a QNX 8.0 x86_64 VirtualBox guest on UDP 5005.
These bench runs are separate from the [simulator and CPU load trials](TIMING.md).

[Open the packet viewer](packets.html#packet-25) locally. Start at 25, then move back to 16 and forward to 21. Use the arrow keys or slider to step through all 52 requests. **Console** shows a guest screenshot near that time. A highlighted log line marks a sequence match. Two successful requests fall between guest samples and the eight timeouts have no matching reply. **USB 2** and **Uploads** contain the second run. Search for `#106 ` and `seq 106` respectively. The tabs contain recorded data only.

You can also open the two logs for each run side by side. Match `[GATEWAY] #25` on USB to
`seq 25` in the guest. USB timestamps mark when the host read a line. Serial
buffering and periodic guest snapshots can shift or skip rows, so use the sequence
numbers to match events. The firmware's `round trip` and `[CYCLE]` fields give
elapsed times measured on the ESP32. The QNX deadline covers packet arrival at
`io-sock` through the return of `sendto()`.

## Disconnect and recovery at 08:27 WIB

[ESP32 USB log and host link events](results/physical-20261214-link-node.txt) ·
[QNX stats, status and uploader samples](results/physical-20261214-link-qnx.txt)

The host disconnected the guest's first network adapter for 19.07 seconds.
The ESP32 stayed on Wi-Fi. Communication took additional time to recover.

| Sequence | What the two logs show |
|---|---|
| 12 | Last reply before the interruption. QNX later marks this same reading offline. |
| 13–15 | Each request timed out at 300 ms. The node retained the last gateway reply during its 10 s grace period. |
| 16–20 | Five more timeouts. The ESP32 used local thresholds. Its upload worker logged five live PUTs and one history POST with HTTP 200. |
| 21–22 | The packet for 21 reported FALLBACK because the mode is sampled before the reply arrives. The node received a reply in 27 ms and returned to GATEWAY during that cycle. The guest saw the new mode in packet 22. |
| 23–25 | A change in the bench target triggered predictive yellow at 124.4 cm on 23. On 25 QNX still requested KUNING at 86.3 cm. The ESP32's own threshold remained HIJAU and it requested yellow over ESP-NOW. |
| 30 | The ESP32 resent the packet and received a reply at 158 ms. |

The ESP32 received **44 replies for 52 readings**. All eight timeouts and one
successful exchange included a retry. The guest counted 45 packets and replies,
including one stale packet consistent with the retry at 30. Its peak internal
latency was 1,021 µs with zero 10 ms deadline misses. The 51 successive cycle
intervals were 3,000–3,009 ms, including the fallback uploads.

The QNX uploader reported DNS resolution failures in this run. The HTTP successes
here came from the ESP32. The movement of a bench target cannot establish a
real-world rise rate or warning lead time. ESP-NOW send results only establish
that the node requested a display change. Physical motion was not measured.

## QNX upload after network startup at 08:30 WIB

[ESP32 USB log](results/physical-20261214-cloud-node.txt) ·
[QNX stats, status and uploader samples](results/physical-20261214-cloud-qnx.txt)

In the rebuilt guest, the uploader started after DHCP and resolver setup. The ESP32
received **32 replies for sequences 76–107**, with no retries and no timeouts.
Round trips ranged from 8 to 21 ms with a 10 ms median. All 160 ultrasonic pings
were accepted. The guest's final snapshot recorded 32 decisions, zero deadline
misses, a 272 µs median and a 715 µs peak.

For an end-to-end example, find sequence 106 in both logs and the QNX
`PUT weather_station 200` line for that sequence. The guest sampled the last
uploader line periodically. Its transcript shows 28 distinct successful live PUT
sequence numbers and two samples showing HTTP 200 for a history POST. Sampling
the last line cannot establish the total number of cloud requests.

The published captures omit network setup details and trim trailing whitespace.
Neither run uses the intentionally blocking slow-cloud demo build.

## Later spot check

In a separate [USB check](results/physical-20261214-later.txt) at 10:58 WIB, 35 of 36 requests received replies. Packet 62 timed out. Packet 75 received a reply after a retry at 220 ms. Median round trip among replies was 12 ms. The board had restarted between sessions and sequence numbers were reused. A host suspension had also shifted the guest clock relative to the host. Keep the sessions separate and use the device's reported round trip. The excerpt includes every gateway outcome in the check.
