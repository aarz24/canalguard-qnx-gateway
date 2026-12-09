#!/bin/sh
# End-to-end check on the QNX target: start canalguardd, play every cg-sim
# scenario against it, print PASS/FAIL per scenario. Exit code 0 = all passed.
cd "$(dirname "$0")" || exit 1

./canalguardd > gw.log 2>&1 &
GW=$!
sleep 1

fail=0
run() {
    name=$1
    shift
    if ./cg-sim -q "$@"; then :; else fail=1; fi
}

run steady  -n 1 -s steady -e 0
run flood   -n 2 -s flood  -e 0,1,2
run recede  -n 3 -s recede -e 2,1,0
run noisy   -n 4 -s noisy  -e 0,1
run corrupt -n 5 -s flood  -e 0,1,2 -c 10
run dropout -n 6 -s dropout -e 1 -g 2000

kill $GW
sleep 1
echo "--- gateway log (tail) ---"
tail -n 12 gw.log
if [ $fail = 0 ]; then echo "E2E: ALL PASSED"; else echo "E2E: FAILED"; fi
exit $fail
