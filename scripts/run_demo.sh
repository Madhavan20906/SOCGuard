#!/bin/sh
# Run on the QNX target as root, from the directory holding bin/ and data/.
#   sh run_demo.sh <host-ip>          e.g. sh run_demo.sh 192.168.133.1
HOST=${1:-}
cd "$(dirname "$0")"   # expects bin/ and data/ next to this script

slay -f bms_supervisor soc_gru soc_ekf bms_sensor bms_load 2>/dev/null
sleep 1

./bin/bms_sensor -f data/cell_demo.csv &
sleep 1
cat /dev/bms/cell0

if [ -n "$HOST" ]; then
    exec ./bin/bms_supervisor -u "$HOST":5005
else
    exec ./bin/bms_supervisor
fi

# ---- demo script (second shell on the target) ----------------------------------
#  1. crash:        slay soc_gru                 -> EKF takes over, GRU respawns, warms up, back to GRU
#  2. hang:         slay -s SIGUSR1 soc_gru      -> deadline misses, watchdog SIGKILL, respawn
#  3. glitch:       slay -s SIGUSR2 soc_gru      -> 3 missed deadlines, EKF covers, no restart
#  4. load (RT):    ./bin/bms_load -p 10 &       -> zero misses, jitter stays in microseconds
#  5. load (naive): restart supervisor with  -p 10 -w 10  and rerun step 4 -> misses + ms jitter
#  stop load:       slay bms_load
