#!/bin/sh
# Runs data/test/dnstest in QEMU against a hostile nameserver
# (dns_host.py: the whole network, through QEMU's socket backend), on a copy
# of Output/test.img (Output/tests/dns.img) whose etc/resolv.conf names it
# (10.0.2.2). The startup module must be built with the test line (see
# Docs/UserPrograms.md, dnstest) and the test disk made again
# (tools/make_test_disk.sh); the guest's serial output goes to
# Output/tests/dns.log, the queries the nameserver saw to
# Output/tests/dns_host.log. QEMU's e1000e: its older e1000 model holds a
# frame back after a burst of forged ones until the guest sends (Docs/PosixSockets.md).
cd "$(dirname "$0")/../.." || exit 1
mkdir -p Output/tests
QOSFS=${QOSFS:-Output/qosfs/qosfs}
cp Output/test.img Output/tests/dns.img || exit 1
printf 'nameserver 10.0.2.2\n' > Output/tests/resolv.conf
"$QOSFS" Output/tests/dns.img put Output/tests/resolv.conf etc/resolv.conf > /dev/null || exit 1
python3 -I -u tools/tests/dns_host.py "${HOST_SECONDS:-80}" 47001 47002 > Output/tests/dns_host.log 2>&1 &
host=$!
IMG=Output/tests/dns.img WAIT=${WAIT:-70} ./run.sh --headless Output/tests/dns.png --serial Output/tests/dns.log -- \
	-nic socket,model=e1000e,udp=127.0.0.1:47001,localaddr=127.0.0.1:47002 > /dev/null 2>&1
wait $host
grep -a "dnstest" Output/tests/dns.log
cat Output/tests/dns_host.log
