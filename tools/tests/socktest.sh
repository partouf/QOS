#!/bin/sh
# Runs test/socktest in QEMU against its host side (socktest_host.py), on a
# copy of Output/qos.img with a temporary mods/startup that runs only it.
# The startup module must be built with the test line (see Docs/UserPrograms.md,
# socktest); the guest's serial output goes to Output/tests/socktest.log.
cd "$(dirname "$0")/../.." || exit 1
mkdir -p Output/tests
python3 -I tools/tests/socktest_host.py "${HOST_SECONDS:-100}" > Output/tests/socktest_host.log 2>&1 &
host=$!
IMG=Output/qos.img WAIT=${WAIT:-100} ./run.sh --headless Output/tests/socktest.png --serial Output/tests/socktest.log -- \
	-netdev user,id=n0,hostfwd=tcp:127.0.0.1:7000-10.0.2.15:7000,hostfwd=udp:127.0.0.1:7001-10.0.2.15:7001 \
	-device e1000,netdev=n0 > /dev/null 2>&1
wait $host
grep -a "socktest" Output/tests/socktest.log
cat Output/tests/socktest_host.log
