#!/bin/sh
# cg-cloud isolation check on the QNX target. A simulated node sends 20 packets/s
# for 30 s while cg-cloud (dry run, 1 s interval) reads the gateway's state through
# devctl() on the status file. Meanwhile cg-cloud is stalled for 10 s (SIGUSR1),
# killed, and restarted. The gateway must answer every packet on time throughout.
cd "$(dirname "$0")" || exit 1
PORT=5105
DIR=/dev/canalguard-test
fail=0
check() { if [ "$1" = 0 ]; then echo "PASS $2"; else echo "FAIL $2"; fail=1; fi; }

./canalguardd -p $PORT -r $DIR > cl-gw.log 2>&1 < /dev/null &
GW=$!
sleep 1
kill -0 "$GW" || { cat cl-gw.log; exit 1; }
./cg-cloud -d -i 1 -n 41 -s $DIR/status > cl-cloud.log 2>&1 < /dev/null &
CL=$!

./cg-sim -q -p $PORT -n 41 -s flood -t 50 -k 600 -T 40 -e 0,1,2 > cl-sim.log 2>&1 &
SIMPID=$!
sleep 5
kill -USR1 $CL                       # cloud stalls for 10 s per upload
sleep 12
kill -USR1 $CL                       # stall off
sleep 1
kill -KILL "$CL"                     # terminate only our dry-run test uploader
wait "$CL" 2>/dev/null
sleep 3
./cg-cloud -d -i 1 -n 41 -s $DIR/status >> cl-cloud.log 2>&1 < /dev/null &
CL=$!
wait $SIMPID
SIM=$?
./cg-cloud -d -1 -s $DIR/status > cl-default.log 2>&1
check $? "default uploader read a snapshot"
grep -q 'no fresh reading for node 1' cl-default.log && ! grep -q 'would PUT' cl-default.log
check $? "default uploader skips simulated node 41 when node 1 is missing"
sleep 2
kill $CL $GW
sleep 1

cat cl-sim.log
grep '^final:' cl-gw.log
echo "--- cg-cloud log (excerpt) ---"
grep -E 'stall|pid|would PUT' cl-cloud.log | sed 's/would PUT weather_station: .*"distance":\([0-9.]*\).*"level":"\([A-Z]*\)".*/would PUT weather_station (distance \1 cm, \2)/' | uniq -c | head -n 12
check $SIM "600 replies within 40 ms while cg-cloud was stalled, killed and restarted"
grep -Eq '^final: 600 decisions .*misses 0 ' cl-gw.log
check $? "0 deadline misses"
grep -q 'simulated network stall' cl-cloud.log
check $? "cg-cloud did stall"
[ "$(grep -c 'cg-cloud: pid' cl-cloud.log)" -ge 2 ]
check $? "cg-cloud was restarted after being killed"
grep -q '"gateway":{"os":"QNX 8.0","node_id":41' cl-cloud.log
check $? "cg-cloud read node 41 through devctl"
grep -q '"sensor_flags":31,' cl-cloud.log
check $? "cloud payload preserves simulator sensor flags"
if [ $fail = 0 ]; then echo "CLOUD CHECK: ALL PASSED"; else echo "CLOUD CHECK: FAILED"; fi
exit $fail
