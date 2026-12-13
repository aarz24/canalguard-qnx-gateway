#!/bin/sh
# End-to-end check on the QNX target: start canalguardd, play every cg-sim
# scenario against it, print PASS/FAIL per scenario. Exit code 0 = all passed.
cd "$(dirname "$0")" || exit 1
# Own port and node ids, so a real sensor node (id 1, port 5005) never mixes into the test.
PORT=5105

./canalguardd -p $PORT -r /dev/canalguard-test > gw.log 2>&1 < /dev/null &
GW=$!
sleep 1
kill -0 "$GW" || { cat gw.log; exit 1; }

fail=0
./cg-sim -p 5005 -k 1 -q >/dev/null 2>&1
if [ "$?" = 2 ]; then
    echo "PASS simulator rejects the physical port"
else
    echo "FAIL simulator accepted the physical port"
    fail=1
fi
run() {
    if ./cg-sim -q -p $PORT "$@"; then :; else fail=1; fi
}

run -n 11 -s steady  -e 0
run -n 12 -s flood   -e 0,1,2
run -n 13 -s recede  -e 2,1,0
run -n 14 -s noisy   -e 0,1
run -n 15 -s flood   -e 0,1,2 -c 10
run -n 16 -s dropout -e 1 -g 2000
run -n 17 -s dropout -e 1 -g 11000
# 4 cm/min rise played with 3 s of node time per packet: KUNING must come early, above 50 cm.
run -n 18 -s flood-slow -w 3000 -e 0,1,2 -a 50

kill $GW
sleep 1

# Node 17 went silent for about 11 s: the 500 ms link check must flag it 10.0-10.5 s after its last packet.
if grep -Eq 'node 17: OFFLINE after 10\.[0-5] s' gw.log; then
    echo "PASS offline   node 17: $(grep 'node 17: OFFLINE' gw.log)"
else
    echo "FAIL offline   node 17 was not reported OFFLINE 10.0-10.5 s after its last packet"
    fail=1
fi
if grep -q 'node 17: back ONLINE' gw.log; then
    echo "PASS online    node 17: $(grep 'node 17: back ONLINE' gw.log)"
else
    echo "FAIL online    node 17 was not reported back ONLINE"
    fail=1
fi
if grep -Eq 'node 18: HIJAU -> KUNING at ([5-9][0-9]|1[0-9][0-9])\.[0-9] cm \(predictive\)' gw.log; then
    echo "PASS early     node 18: $(grep 'node 18: HIJAU -> KUNING' gw.log)"
else
    echo "FAIL early     node 18 got no predictive KUNING above 50 cm"
    fail=1
fi

echo "--- gateway log (tail) ---"
tail -n 14 gw.log
if [ $fail = 0 ]; then echo "E2E: ALL PASSED"; else echo "E2E: FAILED"; fi
exit $fail
