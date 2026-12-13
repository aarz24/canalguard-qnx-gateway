#!/bin/sh
# /dev/canalguard check on the QNX target: the files, the ctl command, and two
# readers hammering the status file at priority 10 while a node sends 20 packets/s.
cd "$(dirname "$0")" || exit 1
PORT=5105
DIR=/dev/canalguard-test
fail=0
check() { if [ "$1" = 0 ]; then echo "PASS $2"; else echo "FAIL $2"; fail=1; fi; }

./canalguardd -p $PORT -r $DIR > rm.log 2>&1 < /dev/null &
GW=$!
sleep 1
kill -0 "$GW" || { cat rm.log; exit 1; }
./cg-sim -q -p $PORT -n 31 -s flood -t 20 -k 100 > /dev/null 2>&1

echo "--- ls -l $DIR ---"
ls -l $DIR
cat $DIR/status > rm-status.txt
check $? "cat $DIR/status"
echo "--- $DIR/status ---"
cat rm-status.txt
grep -q '"id": 31,' rm-status.txt && grep -q '"level": "MERAH"' rm-status.txt
check $? "status shows node 31 at MERAH"
cat $DIR/stats > rm-stats.txt
echo "--- $DIR/stats ---"
cat rm-stats.txt
grep -q '^decisions 100,' rm-stats.txt
check $? "stats counts 100 decisions"
echo reset > $DIR/ctl
check $? "write reset to ctl"
grep -q '^decisions 0,' $DIR/stats
check $? "stats shows 0 decisions after reset"
if echo bogus > $DIR/ctl 2>/dev/null; then r=1; else r=0; fi
check $r "ctl rejects unknown commands"
if echo x > $DIR/status 2>/dev/null; then r=1; else r=0; fi
check $r "status can't be written"

# Two readers at priority 10 open and read the status file as fast as they can.
touch /tmp/cg-hammer
for r in 1 2; do
    ( n=0; while [ -f /tmp/cg-hammer ]; do cat $DIR/status > /dev/null; n=$((n+1)); done; echo $n > /tmp/cg-hammer.$r ) &
done
./cg-sim -q -p $PORT -n 32 -s flood -t 50 -k 600 -T 40 -e 0,1,2 > rm-sim.log 2>&1
SIM=$?
rm -f /tmp/cg-hammer
sleep 2
READS=$(( $(cat /tmp/cg-hammer.1) + $(cat /tmp/cg-hammer.2) ))
rm -f /tmp/cg-hammer.1 /tmp/cg-hammer.2
cat rm-sim.log
kill $GW
sleep 1
grep '^final:' rm.log
check $SIM "600 replies within 40 ms while two readers read the status file $READS times"
grep -Eq '^final: 600 decisions .*misses 0 ' rm.log
check $? "0 deadline misses with the readers running"
if [ $fail = 0 ]; then echo "RESMGR CHECK: ALL PASSED"; else echo "RESMGR CHECK: FAILED"; fi
exit $fail
