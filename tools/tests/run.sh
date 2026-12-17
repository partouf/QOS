#!/bin/sh
# The host tests: the pure parts of QOS (protocol code, file formats: files
# that include only standard headers) built unchanged with the host
# compiler, with the address and undefined-behaviour sanitizers, and run.
# Each test prints "NAME: N checks, M failed" and exits with M.
#
#   tools/tests/run.sh            every test
#   tools/tests/run.sh tcp ...    only those (netstack tcp tcp_connection telnet syslog names sockets partitions thermal key_sequences escape_sequences monocypher dns report_descriptor hotkeys config disk_interface)
#
# HOST_CXX=path for another compiler (default gcc 16.2 from
# /opt/compiler-explorer, HOST_CC its C compiler, HOST_LIB its run-time
# libraries); the binaries go to Output/tests. A test's C files that aren't
# C++ (musl's) are compiled as C first (c_sources_of).
set -e
cd "$(dirname "$0")/../.."

HOST_CXX=${HOST_CXX:-/opt/compiler-explorer/gcc-16.2.0/bin/g++}
HOST_CC=${HOST_CC:-/opt/compiler-explorer/gcc-16.2.0/bin/gcc}
HOST_LIB=${HOST_LIB:-/opt/compiler-explorer/gcc-16.2.0/lib64}
FLAGS="-std=c++26 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
# third-party C as it is: the sanitizers, not our warnings
C_FLAGS="-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all"
MUSL=third_party/musl/src/network
NETSTACK=Src/modules/netstack
CONFIG=Src/cpp/config/config_reader.cpp
TESTS="netstack tcp tcp_connection telnet syslog names sockets partitions thermal key_sequences escape_sequences monocypher dns report_descriptor hotkeys config disk_interface"
ATA=Src/modules/ata

# sources_of NAME: the test and the files it tests
sources_of() {
	case $1 in
	netstack) echo "tools/tests/netstack_test.cpp $NETSTACK/arp.cpp $NETSTACK/checksum.cpp $NETSTACK/ethernet.cpp
		$NETSTACK/icmp.cpp $NETSTACK/ipv4.cpp $NETSTACK/neighbours.cpp $NETSTACK/settings_file.cpp $NETSTACK/udp.cpp $CONFIG" ;;
	tcp) echo "tools/tests/tcp_test.cpp $NETSTACK/checksum.cpp $NETSTACK/ipv4.cpp $NETSTACK/tcp_segment.cpp
		$NETSTACK/tcp_timer.cpp $NETSTACK/byte_ring.cpp $NETSTACK/tcp_settings.cpp $CONFIG" ;;
	tcp_connection) echo "tools/tests/tcp_connection_test.cpp $NETSTACK/tcp_connection.cpp $NETSTACK/checksum.cpp
		$NETSTACK/ipv4.cpp $NETSTACK/tcp_segment.cpp $NETSTACK/tcp_timer.cpp $NETSTACK/byte_ring.cpp
		$NETSTACK/tcp_settings.cpp $CONFIG" ;;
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
	dns) echo "tools/tests/dns_test.cpp" ;;
	disk_interface) echo "tools/tests/disk_interface_test.cpp Src/modules/usb/disk_interface.cpp" ;;
	hotkeys) echo "tools/tests/hotkeys_test.cpp Src/modules/hotkeys/settings.cpp $CONFIG" ;;
	config) echo "tools/tests/config_test.cpp Src/modules/startup/display_settings.cpp Src/modules/hotkeys/settings.cpp
		$NETSTACK/settings_file.cpp $NETSTACK/tcp_settings.cpp $NETSTACK/ipv4.cpp $NETSTACK/checksum.cpp $CONFIG" ;;
	report_descriptor) echo "tools/tests/report_descriptor_test.cpp Src/modules/usb/report_descriptor.cpp" ;;
	*) echo "error: no host test $1 (one of: $TESTS)" >&2; exit 1 ;;
	esac
}

# c_sources_of NAME: its C files, compiled as C with c_flags_of NAME
c_sources_of() {
	case $1 in
	dns) echo "$MUSL/lookup_name.c $MUSL/res_mkquery.c $MUSL/dns_parse.c $MUSL/dn_expand.c tools/tests/dns_stubs.c" ;;
	esac
}

# (musl's: its glue header first, as libposix builds it, tools/build_lib.sh;
# the host C library's own <features.h>, and its <resolv.h> with musl's
# internal names from QOS's)
c_flags_of() {
	case $1 in
	dns) echo "-std=gnu99 -D_GNU_SOURCE -include third_party/musl/qos/musl_qos.h -include third_party/musl/qos/resolv.h
		-iquote third_party/musl/qos -I$MUSL" ;;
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
	config) echo "-ISrc/modules/startup -ISrc/modules/hotkeys -I$NETSTACK -ISrc/cpp/include" ;;
	hotkeys) echo "-ISrc/modules/hotkeys -ISrc/cpp/include" ;;
	report_descriptor | disk_interface) echo "-ISrc/modules/usb" ;;
	key_sequences) echo "-ISrc/modules/channels -ISrc/cpp/include" ;;
	esac
}

mkdir -p Output/tests
failed=0
for name in ${*:-$TESTS}; do
	sources=$(sources_of "$name")
	c_objects=""
	for c_source in $(c_sources_of "$name"); do
		c_object="Output/tests/${name}_$(basename "${c_source%.c}").o"
		# shellcheck disable=SC2046,SC2086
		"$HOST_CC" $C_FLAGS $(c_flags_of "$name") -c "$c_source" -o "$c_object"
		c_objects="$c_objects $c_object"
	done
	# shellcheck disable=SC2046,SC2086
	"$HOST_CXX" $FLAGS $(includes_of "$name") $sources $c_objects -o "Output/tests/$name" -Wl,-rpath,"$HOST_LIB"
	"Output/tests/$name" || failed=1
done
exit $failed
