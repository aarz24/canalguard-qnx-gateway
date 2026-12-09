#!/bin/sh
# Stress tests on the QNX target. Start it above the CPU load, so it keeps running:
#   on -p 30f sh /data/canalguard/stress.sh
#
# Each run: canalguardd (base priority 10) and a simulated sensor node sending
# 20 packets/s for 30 s, each reply expected within 40 ms. The CPU-load runs add
# cg-hog: busy SCHED_FIFO 15 threads on every CPU, which freeze everything below
# priority 15 (shells, sshd, and canalguardd's own report thread).
cd "$(dirname "$0")" || exit 1
PORT=5105
STEPS=600
SIM_OPTS="-q -p $PORT -s flood -t 50 -k $STEPS -T 40"

num() { sed -n "s/.*$1 \([0-9][0-9]*\).*/\1/p" | head -n 1; }

run() {   # $1: label, $2: canalguardd options, $3: hog or none, $4: node id
    on -p 10r ./canalguardd -p $PORT $2 > stress-gw.log 2>&1 < /dev/null &
    GW=$!
    sleep 1
    : > stress-hog.log
    if [ "$3" = hog ]; then
        ./cg-hog -p 15 -t 31 > stress-hog.log 2>&1 &
        HOG=$!
        sleep 1
    fi
    ./cg-sim $SIM_OPTS -n $4 > stress-sim.log 2>&1
    SIM=$?
    if [ "$3" = hog ]; then wait $HOG; fi
    kill $GW
    sleep 2
    echo "== $1 =="
    cat stress-hog.log
    cat stress-sim.log
    grep -E '^final:|socket-buffer wait' stress-gw.log
    REPLIES=$(num replies < stress-sim.log)
    MISSES=$(grep '^final:' stress-gw.log | num misses)
}

run "baseline: real-time priorities, no load" "" none 21
B_SIM=$SIM; B_MISSES=$MISSES
run "CPU load: real-time priorities" "" hog 22
L_SIM=$SIM; L_MISSES=$MISSES
run "CPU load: real-time priorities OFF (canalguardd -N)" "-N" hog 23
N_LATE=$((STEPS - ${REPLIES:-0})); N_MISSES=$MISSES

fail=0
echo "== summary =="
if [ $B_SIM = 0 ] && [ "$B_MISSES" = 0 ]; then
    echo "PASS baseline: $STEPS of $STEPS replies within 40 ms, 0 deadline misses"
else
    echo "FAIL baseline"; fail=1
fi
if [ $L_SIM = 0 ] && [ "$L_MISSES" = 0 ]; then
    echo "PASS CPU load, real-time priorities: $STEPS of $STEPS replies within 40 ms, 0 deadline misses"
else
    echo "FAIL CPU load, real-time priorities"; fail=1
fi
if [ "$N_LATE" -gt 0 ]; then
    echo "PASS CPU load, priorities OFF: the gateway stalled as expected ($N_LATE of $STEPS replies late or missing, ${N_MISSES:-?} deadline misses)"
else
    echo "FAIL CPU load, priorities OFF: expected the gateway to stall"; fail=1
fi
rm -f stress-gw.log stress-hog.log stress-sim.log
if [ $fail = 0 ]; then echo "STRESS: ALL PASSED"; else echo "STRESS: FAILED"; fi
exit $fail
