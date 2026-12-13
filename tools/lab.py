"""Run an isolated QNX lab on an existing VM. Never deploy cloud credentials."""
import argparse
from datetime import datetime
import hashlib
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
BIN = ROOT / "gateway/build/qnx-x86_64"
CONFIG = ROOT / "vm/ssh_config"
SCRIPTS = ("e2e", "rt_check", "resmgr_check", "cloud_check", "stress")
PROGRAMS = ("canalguardd", "cg_tests", "cg-sim", "cg-hog", "cg-cloud")
TARGET = "canalguard-vm"


def run(command, log=None):
    print(">", " ".join(map(str, command)), flush=True)
    if log is None:
        subprocess.run(command, check=True)
        return
    with log.open("xb") as out:
        result = subprocess.run(command, stdout=out, stderr=subprocess.STDOUT)
    print(log.read_text(errors="replace"))
    result.check_returncode()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stress", type=int, choices=range(1, 6),
                        help="also saturate the two lab vCPUs this many times")
    parser.add_argument("--check", action="store_true", help="validate inputs without SSH")
    args = parser.parse_args()
    files = [BIN / p for p in PROGRAMS]
    files += [ROOT / "gateway/test" / (p + ".sh") for p in SCRIPTS]
    digests = []
    for path in files:
        data = path.read_bytes()
        if path.suffix == ".sh":
            if b"\r" in data or b"5105" not in data or b"/dev/canalguard-test" not in data:
                raise ValueError(f"Check LF endings and test isolation in {path}")
        elif data[:4] != b"\x7fELF" or data[18:20] != b"\x3e\x00":
            raise ValueError(f"Expected x86-64 ELF program at {path}")
        digests.append(hashlib.sha256(data).hexdigest() + "  " + path.name)
    print("\n".join(digests))
    if args.check:
        return
    if not CONFIG.is_file():
        parser.error("Missing vm/ssh_config. Start the VM first, see docs/TUTORIAL.md.")
    stamp = datetime.now().strftime("%Y%m%d-%H%M%S-%f")
    out = ROOT / "gateway/build/lab" / stamp
    out.mkdir(parents=True)
    (out / "sha256.txt").write_text("\n".join(digests) + "\n")
    remote = "/tmp/cg-lab-" + stamp
    ssh = ["ssh", "-F", str(CONFIG), TARGET]
    print(f"Results in {out}. Lab files in {remote} on QNX.")
    run(ssh + ["uname -a && test ! -e /dev/canalguard-test/status && mkdir " + remote],
        out / "target.txt")
    run(["scp", "-q", "-F", str(CONFIG), *map(str, files), TARGET + ":" + remote + "/"])
    cd = "cd " + remote + " && "
    run(ssh + [cd + "chmod +x " + " ".join(PROGRAMS) + " && ./cg_tests"], out / "unit.txt")
    for script in SCRIPTS[:-1]:
        run(ssh + [cd + "sh " + script + ".sh"], out / (script + ".txt"))
    failed = []
    for i in range(args.stress or 0):
        try:
            run(ssh + [cd + "on -p 30f sh stress.sh"], out / f"stress-{i+1}.txt")
        except subprocess.CalledProcessError as e:
            if e.returncode != 1:
                raise
            failed.append(i+1)
    if failed:
        sys.exit(f"Stress runs {failed} failed. Keep all logs, including misses.")
    print("Lab passed. Review raw output before reporting results.")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        sys.exit(f"Lab stopped: {exc}")
