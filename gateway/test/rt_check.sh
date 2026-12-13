#!/bin/sh
# Real-time structure check on the QNX target. Starts canalguardd, shows its
# threads and their priorities, plays a 20 Hz flood for 60 s and requires
# every decision to meet the 10 ms deadline. Exit code 0 = passed.
cd "$(dirname "$0")" || exit 1
# Own port and node id, so a real sensor node (id 1, port 5005) never mixes into the test.
PORT=5105

./canalguardd -p $PORT -r /dev/canalguard-test > rt.log 2>&1 < /dev/null &
GW=$!
sleep 1
kill -0 "$GW" || { cat rt.log; exit 1; }
echo "--- canalguardd threads (pidin) ---"
pidin -p canalguardd | grep -E "^ *$GW "
alert=$(pidin -p canalguardd | grep -E "^ *$GW " | grep -c ' 50f ')
rx=$(pidin -p canalguardd | grep -E "^ *$GW " | grep -c ' 40f ')

./cg-sim -q -p $PORT -n 11 -s flood -t 50 -k 1200 -e 0,1,2
sim=$?
kill $GW
sleep 1
echo "--- gateway log ---"
cat rt.log

fail=0
check() {
    if [ "$1" = 0 ]; then echo "PASS $2"; else echo "FAIL $2"; fail=1; fi
}
[ "$alert" -ge 1 ]; check $? "alert thread runs SCHED_FIFO at priority 50"
[ "$rx" -ge 1 ]; check $? "rx thread runs SCHED_FIFO at priority 40"
check $sim "simulated node: 1200 packets at 20 Hz, every reply valid, levels 0,1,2"
grep -Eq '^final: 1200 decisions .*misses 0 ' rt.log; check $? "1200 decisions, 0 deadline misses"
grep -q 'effective priority while handling packets: 50' rt.log; check $? "alert thread kept priority 50 while handling pulses from the priority-40 rx thread"
if [ $fail = 0 ]; then echo "RT CHECK: ALL PASSED"; else echo "RT CHECK: FAILED"; fi
exit $fail
