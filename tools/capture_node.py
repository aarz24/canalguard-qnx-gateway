"""Read-only ESP32 bench capture. Requires pyserial. No DTR/RTS reset or uploads."""
import argparse
import datetime
from pathlib import Path
import re
import time

# Never save connection banners, device identifiers, network details or secrets.
RECORD = re.compile(
    r"^\[(?:GATEWAY\]\s+#\d+ (?:-> \w+ \([\w-]+\).*?round trip \d+ ms(?: \(sent twice\))?|no reply within \d+ ms)"
    r"|ALERT\]\s+mode (?:GATEWAY|FALLBACK) \| (?:gateway \w+, )?own \w+ -> show \w+(?: \(last gateway reply\))?"
    r"|ESP-NOW\]\s+Sent #\d+ level=\d \(\w+\) dist=-?[\d.]+ cm (?:OK|FAILED)"
    r"|DHT22\]\s+(?:Read failed|Temp:)"
    r"|ULTRASONIC\]\s+(?:No echo in range|[\d.]+ cm))"
)


def capture(port, seconds, dest):
    import serial
    device = serial.Serial(baudrate=115200, timeout=0.5)
    device.port = port
    device.dtr = device.rts = False
    device.open()
    with device, dest.open("x", encoding="utf-8", newline="\n") as out:
        print("# ESP32 bench capture UTC", datetime.datetime.now(datetime.timezone.utc).isoformat(),
              "| seconds since start | ESP-NOW is a transmit request, not actuator feedback", file=out)
        start = time.monotonic()
        while time.monotonic() - start < seconds:
            line = device.readline().decode("utf-8", "replace").strip()
            m = RECORD.match(line)
            if not m:
                continue
            record = m[0].replace("Temp:", "Read OK")
            result = f"{time.monotonic()-start:8.3f}  {record}"
            print(result, flush=True)
            print(result, file=out, flush=True)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("dest", type=Path)
    p.add_argument("--seconds", type=int, choices=None, default=90)
    p.add_argument("--port", default="COM7")
    args = p.parse_args()
    if not 1 <= args.seconds <= 3600:
        p.error("Choose a duration from 1 to 3600 seconds.")
    capture(args.port, args.seconds, args.dest)
