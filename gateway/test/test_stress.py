"""Exercise stress.sh grading with fake lab programs. No QNX, sockets or CPU load."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


SHELL = (r"C:\Program Files\Git\bin\bash.exe" if os.name == "nt" else "sh")
TEST = Path(__file__).resolve().parent
FAKES = {
    "on": """
echo 'final: 600 decisions | misses 0 (deadline 10000 us)'
exec sleep 12
""",
    "cg-hog": """
test "$fault" != load
""",
    "cg-sim": """
for id in "$@"; do :; done
bad=0
if [ "$id" = 23 ]; then
    status=1; replies=0; timeouts=600
    case "$fault" in
        missing) exit 1 ;;
        wrong-exit) status=2 ;;
        incomplete) timeouts=599 ;;
        corrupt) bad=1 ;;
        no-stall) status=0; replies=600; timeouts=0 ;;
    esac
else
    status=0; replies=600; timeouts=0
fi
echo "node $id: sent 600 (corrupted 0), replies $replies, timeouts $timeouts, bad $bad, wrong-ack 0, answered-corrupt 0 | levels -"
exit "$status"
""",
}


class StressTest(unittest.TestCase):
    def test_grading(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)
            for filename, body in FAKES.items():
                program = path / filename
                program.write_bytes(("#!/bin/sh\n" + body).encode())
                program.chmod(0o755)
            shutil.copyfile(TEST / "stress.sh", path / "stress.sh")
            for fault in ("none", "missing", "load", "wrong-exit", "incomplete", "corrupt", "no-stall"):
                with self.subTest(fault=fault):
                    result = subprocess.run(
                        [SHELL, "-c", 'PATH="$PWD:$PATH"; sleep(){ command sleep 0.10; }; . ./stress.sh', "./stress.sh"],
                        cwd=path, env=dict(os.environ, fault=fault), timeout=20,
                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
                    self.assertEqual(result.returncode, int(fault != "none"), result.stdout)
                    self.assertIn("STRESS: ALL PASSED" if fault == "none" else "FAIL", result.stdout)


if __name__ == "__main__":
    unittest.main()
