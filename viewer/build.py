"""Compile the six archived QNX logs and static UI into one portable page."""

import argparse
import json
import re
from pathlib import Path

HERE = Path(__file__).resolve().parent
LOGS = HERE.parent / "docs/results"
NAMES = ("stress", "stress-repeat", "real-node-cpu-load", "real-node", "cloud_check", "e2e")


def require(condition, message):
    if not condition:
        raise ValueError(message)


def find(pattern, text):
    match = re.search(pattern, text)
    require(match, f"Missing record matching {pattern!r}")
    return match.groups()


def timings(text):
    """Match each simulator test to its gateway summary, including the failed run."""
    packets = re.findall(r"node (\d+): sent (\d+) \(corrupted 0\), replies (\d+), timeouts (\d+)", text)
    summaries = re.findall(
        r"final: (\d+) decisions \| latency p50 (\d+) us, p99 (\d+) us, .*?max (\d+) us, "
        r"mean \d+ us \| misses (\d+) \(deadline (\d+) us\)", text
    )
    require(len(packets) == len(summaries), "Unpaired packet and latency records")
    rows = []
    for packet, summary in zip(packets, summaries):
        keys = ("node", "sent", "replies", "timeouts", "decisions", "p50", "p99", "max", "misses", "deadline")
        row = dict(zip(keys, map(int, packet + summary)))
        require(row["sent"] == row["replies"] + row["timeouts"], "Unaccounted packets")
        require(row["deadline"] == 10000, "Unexpected deadline")
        rows.append(row)
    return rows


def stress(raw):
    """One baseline, priorities enabled and priorities disabled per experiment."""
    result = []
    for name in ("stress", "stress-repeat"):
        rows = timings(raw[name])
        require(len(rows) == (3 if name == "stress" else 12), "Expected 1 + 4 complete stress runs")
        for i in range(0, len(rows), 3):
            baseline, on, off = rows[i:i + 3]
            require([r["node"] for r in (baseline, on, off)] == [21, 22, 23], "Unexpected experiment order")
            require(on["sent"] == off["sent"] == on["decisions"] == 600, "Load duration changed")
            result.append(dict(baseline=baseline, on=on, off=off, source=name))
    # The explanatory copy refers to these historical observations. Fail on drift.
    require(sum(r["on"]["replies"] for r in result) == 3000, "Unexpected RT replies")
    require(sum(r["off"]["replies"] for r in result) == 0, "Unexpected default replies")
    require([r["on"]["misses"] for r in result] == [1, 0, 0, 0, 0], "Review deadline miss copy")
    require(max(r["on"]["max"] for r in result) == 30549, "Review peak duration")
    return result


def device(raw):
    captures = raw["real-node-cpu-load"].split("  during the load ")[1:]
    require(len(captures) == 2, "Expected two physical runs")
    runs = []
    for section in captures:
        replies, timeouts, fallback = map(int, find(
            r"gateway replies (\d+), no reply (\d+), FALLBACK cycles (\d+)", section))
        events = []
        for t, kind, message in re.findall(r"(\d+\.\d+) +\[(GATEWAY|ALERT)\] +(.+)", section):
            event = dict(t=float(t), kind=kind, message=message)
            if kind == "GATEWAY":
                event["seq"] = int(find(r"#(\d+)", message)[0])
                rtt = re.search(r"round trip (\d+) ms", message)
                event["rtt"] = int(rtt[1]) if rtt else None
                require(rtt or "no reply within 300 ms" in message, "Unrecognized serial reply")
            else:
                event["mode"], event["command"] = find(r"mode (GATEWAY|FALLBACK).*show (\w+)", message)
                require(event["command"] == "HIJAU", "Review hardware color translation")
            events.append(event)
        require(len(events) == 14, "Expected seven paired samples in each excerpt")
        require(all(a["t"] <= b["t"] for a, b in zip(events, events[1:])), "Unsorted timestamps")
        runs.append(dict(replies=replies, timeouts=timeouts, fallback=fallback, events=events))
    require([(r["replies"], r["timeouts"], r["fallback"]) for r in runs] ==
            [(10, 0, 0), (0, 9, 6)], "Review physical comparison")
    require(next(e["t"] for e in runs[1]["events"] if e.get("mode") == "FALLBACK") == 20.8,
            "Review first fallback timestamp")
    p99 = int(find(r"p99 (\d+) us", raw["real-node"])[0])
    median = int(find(r"round trip .*? ms \(median (\d+)\)", raw["real-node"])[0])
    return dict(runs=runs, baseline=dict(p99=p99, median=median))


def evidence():
    raw = {}
    for name in NAMES:
        path = LOGS / (name + ".txt")
        # Older Windows PowerShell captures are UTF-16 LE with a BOM.
        encoding = "utf-16" if path.read_bytes().startswith(b"\xff\xfe") else "utf-8-sig"
        raw[name] = path.read_text(encoding=encoding)
    sources = {}
    for name, txt in raw.items():
        stamp = find(r"(\d{4}-\d\d-\d\d [\d:\-]+ WIB)", txt.splitlines()[0])[0]
        sources[name] = dict(file=f"docs/results/{name}.txt", time=stamp, raw=txt)
    cloud, = timings(raw["cloud_check"])
    cloud["pids"] = re.findall(r"cg-cloud: pid (\d+)", raw["cloud_check"])
    cloud["delay"] = int(find(r"simulated network stall, (\d+) s", raw["cloud_check"])[0])
    require(len(set(cloud["pids"])) == 2 and cloud["replies"] == 600 and not cloud["misses"],
            "Review cloud fault results")
    yellow, rate = map(float, find(
        r"HIJAU -> KUNING at ([\d.]+) cm \(predictive\), rising ([\d.]+) cm/min", raw["e2e"]))
    red = float(find(r"KUNING -> MERAH at ([\d.]+) cm \(threshold\)", raw["e2e"])[0])
    require((yellow, rate, red) == (69.6, 4.0, 30.0), "Review simulated level transitions")
    # The start and yellow threshold come from cg_sim.c and alert_logic.h.
    forecast = dict(start=80, rate=rate, predictive=yellow, threshold=50, red=red,
                    lead_s=round((yellow - 50) / rate * 60))
    return dict(version=1, units=dict(p50="us", p99="us", max="us", deadline="us", rtt="ms",
                                     t="s since serial capture", distance="cm", rate="cm/min"),
                sources=sources, load=stress(raw), device=device(raw), cloud=cloud, forecast=forecast)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="Fail if the compiled viewer is stale")
    args = parser.parse_args()
    data = evidence()
    page = (HERE / "page.html").read_text(encoding="utf-8")
    for token, value in {
        "/* STYLES */": (HERE / "style.css").read_text(encoding="utf-8"),
        "<!-- CANAL -->": (HERE / "canal.svg").read_text(encoding="utf-8"),
        "/* APP */": (HERE / "app.js").read_text(encoding="utf-8"),
        "/* DATA */": json.dumps(data, separators=(",", ":")).replace("<", r"\u003c"),
    }.items():
        require(page.count(token) == 1, f"Bad template token {token}")
        page = page.replace(token, value)
    target = HERE / "index.html"
    if args.check:
        require(target.read_text(encoding="utf-8") == page, "Run python viewer/build.py")
    else:
        target.write_bytes(page.encode("utf-8"))
    print("Verified 5 paired trials, 2 serial excerpts, cloud restart, forecast and embedded sources.")


if __name__ == "__main__":
    main()
