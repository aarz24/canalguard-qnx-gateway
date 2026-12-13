#!/bin/sh
# Runs cg-cloud in the background on the QNX target, restarted 2 s after it exits
# or is killed (log: /tmp/cloud.log). It runs at the default priority 10.
#   cloud-bg.sh start | stop | status
cd "$(dirname "$0")" || exit 1
case "$1" in
stop)
    [ -f /tmp/cloud-loop.pid ] && kill "$(cat /tmp/cloud-loop.pid)" 2>/dev/null
    rm -f /tmp/cloud-loop.pid
    slay -f cg-cloud 2>/dev/null
    sleep 1
    ;;
start)
    sh "$0" stop
    nohup sh -c 'while :; do ./cg-cloud -n 1 -c ./cloud.conf; echo "cg-cloud exited ($?), restarting in 2 s"; sleep 2; done' \
        >> /tmp/cloud.log 2>&1 < /dev/null &
    echo $! > /tmp/cloud-loop.pid
    sleep 2
    if pidin -p cg-cloud | grep -q cg-cloud; then echo "cg-cloud running"; else echo "cg-cloud NOT running"; exit 1; fi
    ;;
status)
    pidin -p cg-cloud | grep cg-cloud || echo "cg-cloud not running"
    tail -n 5 /tmp/cloud.log
    ;;
*)
    echo "usage: $0 start | stop | status"
    exit 2
    ;;
esac
