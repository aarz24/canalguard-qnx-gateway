#!/bin/sh
# Starts or stops canalguardd in the background on the QNX target (log: /tmp/gw.log).
# The real sensor node needs it running; the test scripts start their own copy.
#   gw-bg.sh start [canalguardd options]     e.g. gw-bg.sh start -N
#   gw-bg.sh stop
cd "$(dirname "$0")" || exit 1
case "$1" in
stop)
    slay -f canalguardd 2>/dev/null
    sleep 1
    ;;
start)
    shift
    slay -f canalguardd 2>/dev/null
    sleep 1
    nohup ./canalguardd "$@" > /tmp/gw.log 2>&1 < /dev/null &
    sleep 1
    if pidin -p canalguardd | grep -q canalguardd; then echo "canalguardd running $*"; else echo "canalguardd NOT running"; exit 1; fi
    ;;
*)
    echo "usage: $0 start [options] | stop"
    exit 2
    ;;
esac
