#!/bin/bash
# shots.sh SOCKET DIR: a screenshot every 5 seconds through QEMU's second
# monitor (drive.sh with MONITOR=SOCKET), as DIR/tNNN.png, until QEMU stops
sock=$1 dir=$2
mkdir -p "$dir"
for i in $(seq 200); do [ -S "$sock" ] && break; sleep 0.25; done
start=$(date +%s)
while [ -S "$sock" ]; do
	t=$(( $(date +%s) - start ))
	name=$(printf "%s/t%03d" "$dir" $t)
	printf 'screendump %s.ppm\n' "$name" | timeout 3 socat - UNIX-CONNECT:"$sock" >/dev/null 2>&1 || break
	sleep 0.5
	[ -f "$name.ppm" ] && convert "$name.ppm" "$name.png" && rm -f "$name.ppm"
	sleep 4.5
done
