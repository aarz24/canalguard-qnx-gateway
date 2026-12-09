#!/bin/sh
# End-to-end check on the QNX target: start canalguardd, play every cg-sim
# scenario against it, print PASS/FAIL per scenario. Exit code 0 = all passed.
cd "$(dirname "$0")" || exit 1

./canalguardd > gw.log 2>&1 < /dev/null &
GW=$!
sleep 1

fail=0
run() {
    if ./cg-sim -q "$@"; then :; else fail=1; fi
}

run -n 1 -s steady  -e 0
run -n 2 -s flood   -e 0,1,2
run -n 3 -s recede  -e 2,1,0
run -n 4 -s noisy   -e 0,1
run -n 5 -s flood   -e 0,1,2 -c 10
run -n 6 -s dropout -e 1 -g 2000
run -n 7 -s dropout -e 1 -g 11000

kill $GW
sleep 1

# Node 7 went silent for about 11 s: the 500 ms link check must flag it 10.0-10.5 s after its last packet.
if grep -Eq 'node 7: OFFLINE after 10\.[0-5] s' gw.log; then
    echo "PASS offline   node 7: $(grep 'node 7: OFFLINE' gw.log)"
else
    echo "FAIL offline   node 7 was not reported OFFLINE 10.0-10.5 s after its last packet"
    fail=1
fi
if grep -q 'node 7: back ONLINE' gw.log; then
    echo "PASS online    node 7: $(grep 'node 7: back ONLINE' gw.log)"
else
    echo "FAIL online    node 7 was not reported back ONLINE"
    fail=1
fi

echo "--- gateway log (tail) ---"
tail -n 14 gw.log
if [ $fail = 0 ]; then echo "E2E: ALL PASSED"; else echo "E2E: FAILED"; fi
exit $fail
