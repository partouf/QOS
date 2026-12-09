#!/bin/sh
# The host tests: the pure parts of QOS (protocol code, file formats: files
# that include only standard headers) built unchanged with the host
# compiler, with the address and undefined-behaviour sanitizers, and run.
# Each test prints "NAME: N checks, M failed" and exits with M.
#
#   tools/tests/run.sh            every test
#   tools/tests/run.sh tcp ...    only those (netstack tcp tcp_connection telnet syslog names sockets partitions thermal key_sequences escape_sequences monocypher)
#
# HOST_CXX=path for another compiler (default gcc 16.2 from
# /opt/compiler-explorer, HOST_LIB its run-time libraries); the binaries go
# to Output/tests.
set -e
cd "$(dirname "$0")/../.."

HOST_CXX=${HOST_CXX:-/opt/compiler-explorer/gcc-16.2.0/bin/g++}
HOST_LIB=${HOST_LIB:-/opt/compiler-explorer/gcc-16.2.0/lib64}
FLAGS="-std=c++26 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
NETSTACK=Src/modules/netstack
TESTS="netstack tcp tcp_connection telnet syslog names sockets partitions thermal key_sequences escape_sequences monocypher"
ATA=Src/modules/ata

# sources_of NAME: the test and the files it tests
sources_of() {
	case $1 in
	netstack) echo "tools/tests/netstack_test.cpp $NETSTACK/arp.cpp $NETSTACK/checksum.cpp $NETSTACK/ethernet.cpp
		$NETSTACK/ipv4.cpp $NETSTACK/neighbours.cpp $NETSTACK/settings_file.cpp $NETSTACK/udp.cpp" ;;
	tcp) echo "tools/tests/tcp_test.cpp $NETSTACK/checksum.cpp $NETSTACK/ipv4.cpp $NETSTACK/tcp_segment.cpp
		$NETSTACK/tcp_timer.cpp $NETSTACK/byte_ring.cpp $NETSTACK/tcp_settings.cpp $NETSTACK/settings_file.cpp" ;;
	tcp_connection) echo "tools/tests/tcp_connection_test.cpp $NETSTACK/tcp_connection.cpp $NETSTACK/checksum.cpp
		$NETSTACK/ipv4.cpp $NETSTACK/tcp_segment.cpp $NETSTACK/tcp_timer.cpp $NETSTACK/byte_ring.cpp
		$NETSTACK/tcp_settings.cpp $NETSTACK/settings_file.cpp" ;;
	telnet) echo "tools/tests/telnet_test.cpp Src/modules/netterm/telnet.cpp" ;;
	syslog) echo "tools/tests/syslog_test.cpp Src/user/libraries/syslog/message.cpp" ;;
	names) echo "tools/tests/names_test.cpp Src/user/compat/posix/address_text.cpp Src/user/compat/posix/hosts_file.cpp
		Src/user/compat/posix/services.cpp" ;;
	sockets) echo "tools/tests/sockets_test.cpp Src/user/compat/posix/socket_addresses.cpp Src/user/compat/posix/socket_errors.cpp" ;;
	partitions) echo "tools/tests/partitions_test.cpp $ATA/partition_table.cpp $ATA/mbr.cpp $ATA/gpt.cpp $ATA/crc32.cpp" ;;
	thermal) echo "tools/tests/thermal_test.cpp Src/modules/thermal/amd_temperature.cpp" ;;
	key_sequences) echo "tools/tests/key_sequences_test.cpp Src/modules/channels/key_sequences.cpp" ;;
	escape_sequences) echo "tools/tests/escape_sequences_test.cpp Src/modules/channels/escape_sequences.cpp" ;;
	monocypher) echo "tools/tests/monocypher_test.cpp third_party/monocypher/src/monocypher.c" ;;
	*) echo "error: no host test $1 (one of: $TESTS)" >&2; exit 1 ;;
	esac
}

# includes_of NAME: where its headers are
includes_of() {
	case $1 in
	netstack | tcp | tcp_connection) echo "-I$NETSTACK -ISrc/cpp/include" ;;
	telnet) echo "-ISrc/modules/netterm" ;;
	syslog) echo "-ISrc/user/libraries/syslog -ISrc/user/libraries/syslog/include -ISrc/cpp/include" ;;
	names) echo "-ISrc/user/compat/posix" ;;
	sockets) echo "-ISrc/user/compat/posix -ISrc/cpp/include" ;;
	partitions) echo "-I$ATA" ;;
	thermal) echo "-ISrc/modules/thermal" ;;
	key_sequences) echo "-ISrc/modules/channels -ISrc/cpp/include" ;;
	esac
}

mkdir -p Output/tests
failed=0
for name in ${*:-$TESTS}; do
	sources=$(sources_of "$name")
	# shellcheck disable=SC2046,SC2086
	"$HOST_CXX" $FLAGS $(includes_of "$name") $sources -o "Output/tests/$name" -Wl,-rpath,"$HOST_LIB"
	"Output/tests/$name" || failed=1
done
exit $failed
