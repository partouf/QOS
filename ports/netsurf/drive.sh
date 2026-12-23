#!/bin/sh
# Boots the E-350 test disk in QEMU (SMP processors), starts NetSurf through
# probed on terminal 1 (SHARING: own or only), then checks that probed, on
# the shared core, still answers
cd "$(dirname "$0")/../.."
P="timeout 5 python3 tools/probe.py 127.0.0.1:17070"
D=Output/ports/netsurf
: > $D/serial.log
ARGS=${ARGS:-'"-v","http://example.com"'}
SHARING=${SHARING:-own}
QOS_64=1 IMG=Output/test64-e350.img WAIT=${WAIT:-25} ./run.sh --serial $D/serial.log --headless $D/shot.png -- ${MEM:+-m $MEM} ${MONITOR:+-chardev socket,id=mon2,path=$MONITOR,server=on,wait=off -mon chardev=mon2,mode=readline} -nic user,model=e1000,hostfwd=tcp:127.0.0.1:17070-:7070,hostfwd=udp:127.0.0.1:7080-:7080 > $D/run.out 2>&1 &
qemu=$!
for i in $(seq 50); do $P -e 'print("up")' 2>/dev/null | grep -q up && break; sleep 0.2; done
$P -e "print(qos.show(1), qos.run('data/bin/netsurf', {$ARGS}, {sharing='$SHARING', terminal=1, err='data/ns.err', append=true}))"
for i in 1 2 3 4 5 6; do sleep 1; echo "probe $i: $($P -e 'print("alive")' 2>&1 | tail -1)"; done
wait $qemu
