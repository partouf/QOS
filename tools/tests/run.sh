#!/bin/sh
# The host tests: the pure parts of QOS (protocol code, file formats: files
# that include only standard headers) built unchanged with the host
# compiler, with the address and undefined-behaviour sanitizers, and run.
# Each test prints "NAME: N checks, M failed" and exits with M.
#
#   tools/tests/run.sh            every test
#   tools/tests/run.sh tcp ...    only those (the names: TESTS below)
#
# Not among them, named to run: wayland_libwayland (the Wayland protocol code
# against the build machine's libwayland-client) and wayland_server (the
# Wayland server's core against libwayland-client programs); both need
# libwayland-dev, wayland_server its wayland-scanner too.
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
TESTS="netstack tcp tcp_connection telnet syslog malloc names sockets partitions partition_editor logical_sectors thermal key_sequences ftasklist_keys grid monocypher dns report_descriptor hotkeys accounts access ext4_parts memory qos_fs sudod config disk_interface wayland bce_firmware bce_interrupts mount_lines mounts_file hardware nvme installer signing bindist pkg ubuntu api_docs"
WAYLAND=Src/user/wayland/protocol
ATA=Src/modules/ata
BINDIST=Src/user/libraries/bindist
PKG=Src/user/pkg

# sources_of NAME: the test and the files it tests
sources_of() {
	case $1 in
	netstack) echo "tools/tests/netstack_test.cpp $NETSTACK/link/arp.cpp $NETSTACK/ip/checksum.cpp $NETSTACK/link/ethernet.cpp
		$NETSTACK/ip/icmp.cpp $NETSTACK/ip/ipv4.cpp $NETSTACK/link/neighbours.cpp $NETSTACK/settings_file.cpp $NETSTACK/ip/udp.cpp $CONFIG" ;;
	tcp) echo "tools/tests/tcp_test.cpp $NETSTACK/ip/checksum.cpp $NETSTACK/ip/ipv4.cpp $NETSTACK/tcp/tcp_segment.cpp
		$NETSTACK/tcp/tcp_timer.cpp $NETSTACK/tcp/byte_ring.cpp $NETSTACK/tcp/tcp_settings.cpp $CONFIG" ;;
	tcp_connection) echo "tools/tests/tcp_connection_test.cpp $NETSTACK/tcp/tcp_connection.cpp $NETSTACK/ip/checksum.cpp
		$NETSTACK/ip/ipv4.cpp $NETSTACK/tcp/tcp_segment.cpp $NETSTACK/tcp/tcp_timer.cpp $NETSTACK/tcp/byte_ring.cpp
		$NETSTACK/tcp/tcp_settings.cpp $CONFIG" ;;
	telnet) echo "tools/tests/telnet_test.cpp Src/modules/netterm/telnet.cpp" ;;
	syslog) echo "tools/tests/syslog_test.cpp Src/user/libraries/syslog/message.cpp" ;;
	bindist) echo "tools/tests/bindist_test.cpp $BINDIST/responses.cpp $BINDIST/settings.cpp $BINDIST/types.cpp" ;;
	pkg) echo "tools/tests/pkg_test.cpp $PKG/manifest.cpp $PKG/package_versions.cpp $PKG/version_order.cpp $PKG/resolver.cpp $PKG/tar_reader.cpp
		$PKG/records.cpp $BINDIST/settings.cpp $BINDIST/types.cpp" ;;
	ubuntu) echo "tools/tests/ubuntu_test.cpp $PKG/tar_reader.cpp $PKG/ubuntu/deb_file.cpp
		$PKG/ubuntu/debian_versions.cpp $PKG/ubuntu/decompressor.cpp $PKG/ubuntu/dependencies.cpp $PKG/ubuntu/package_list.cpp
		$PKG/ubuntu/release_file.cpp $PKG/ubuntu/rooted_paths.cpp $PKG/ubuntu/stanzas.cpp $PKG/ubuntu/ubuntu_resolver.cpp" ;;
	malloc) echo "tools/tests/malloc_test.cpp" ;;
	names) echo "tools/tests/names_test.cpp Src/user/compat/posix/sockets/address_text.cpp Src/user/compat/posix/sockets/hosts_file.cpp
		Src/user/compat/posix/sockets/services.cpp" ;;
	sockets) echo "tools/tests/sockets_test.cpp Src/user/compat/posix/sockets/socket_addresses.cpp Src/user/compat/posix/sockets/socket_errors.cpp" ;;
	partitions) echo "tools/tests/partitions_test.cpp $ATA/partition_table.cpp $ATA/mbr.cpp $ATA/gpt.cpp $ATA/crc32.cpp" ;;
	logical_sectors) echo "tools/tests/logical_sectors_test.cpp $ATA/logical_sectors.cpp" ;;
	partition_editor) echo "tools/tests/partition_editor_test.cpp $ATA/partition_editor.cpp $ATA/partition_table.cpp $ATA/mbr.cpp
		$ATA/gpt.cpp $ATA/crc32.cpp" ;;
	thermal) echo "tools/tests/thermal_test.cpp Src/modules/thermal/amd_temperature.cpp" ;;
	ftasklist_keys) echo "tools/tests/ftasklist_keys_test.cpp Src/user/ftasklist/keys.cpp" ;;
	key_sequences) echo "tools/tests/key_sequences_test.cpp Src/modules/channels/key_sequences.cpp" ;;
	grid) echo "tools/tests/grid_test.cpp Src/modules/channels/grid.cpp Src/modules/channels/unicode.cpp" ;;
	monocypher) echo "tools/tests/monocypher_test.cpp third_party/monocypher/src/monocypher.c" ;;
	signing) echo "tools/tests/signing_test.cpp Src/cpp/signing/signed_file.cpp Src/cpp/signing/sha256.cpp third_party/monocypher/src/monocypher.c" ;;
	dns) echo "tools/tests/dns_test.cpp" ;;
	disk_interface) echo "tools/tests/disk_interface_test.cpp Src/modules/usb/disk_interface.cpp" ;;
	hotkeys) echo "tools/tests/hotkeys_test.cpp Src/modules/hotkeys/settings.cpp $CONFIG" ;;
	sudod) echo "tools/tests/sudod_test.cpp Src/user/sudod/allowed_lines.cpp Src/user/sudod/passwd_lines.cpp Src/user/sudod/ssh_proof.cpp Src/user/sudod/protocol.cpp Src/user/accounts/password_hash.cpp third_party/monocypher/src/monocypher.c" ;;
	accounts) echo "tools/tests/accounts_test.cpp Src/modules/userenv/accounts/accounts.cpp Src/modules/userenv/accounts/homes.cpp" ;;
	qos_fs) echo "tools/tests/qos_fs_test.cpp Src/cpp/common/qos_fs.cpp Src/cpp/common/spinlock.cpp" ;;
	access) echo "tools/tests/access_test.cpp Src/user/chmod/mode.cpp $(echo Src/modules/fs/ext4/*.cpp) Src/modules/fs/shared_lock.cpp Src/cpp/common/cpuid.cpp" ;;
	memory) echo "tools/tests/memory_test.cpp" ;;
	ext4_parts) echo "tools/tests/ext4_parts_test.cpp Src/modules/fs/ext4/ext4_bits.cpp Src/modules/fs/ext4/ext4_checksums.cpp Src/cpp/common/cpuid.cpp" ;;
	config) echo "tools/tests/config_test.cpp Src/modules/startup/display_settings.cpp Src/modules/hotkeys/settings.cpp
		$NETSTACK/settings_file.cpp $NETSTACK/tcp/tcp_settings.cpp $NETSTACK/ip/ipv4.cpp $NETSTACK/ip/checksum.cpp $CONFIG" ;;
	report_descriptor) echo "tools/tests/report_descriptor_test.cpp Src/modules/usb/report_descriptor.cpp" ;;
	bce_firmware) echo "tools/tests/bce_firmware_test.cpp Src/modules/bce/firmware_file.cpp" ;;
	bce_interrupts) echo "tools/tests/bce_interrupts_test.cpp Src/modules/bce/interrupt_watch.cpp" ;;
	hardware) echo "tools/tests/hardware_test.cpp Src/user/hardware/module_file.cpp Src/user/hardware/matching.cpp" ;;
	nvme) echo "tools/tests/nvme_test.cpp Src/modules/nvme/identify.cpp Src/modules/nvme/transfer.cpp" ;;
	installer) echo "tools/tests/installer_test.cpp Src/user/installer/layout.cpp Src/user/installer/mbr_sector.cpp
		Src/user/installer/network_text.cpp $NETSTACK/ip/ipv4.cpp $NETSTACK/ip/checksum.cpp" ;;
	mounts_file) echo "tools/tests/mounts_file_test.cpp Src/user/mount/mounts_file.cpp" ;;
	mount_lines) echo "tools/tests/mount_lines_test.cpp Src/modules/fs/mount_lines.cpp Src/cpp/common/guid.cpp $CONFIG" ;;
	wayland) echo "tools/tests/wayland_test.cpp $WAYLAND/wire.cpp Output/tests/generated/wayland/protocol.cpp" ;;
	wayland_libwayland) echo "tools/tests/wayland_libwayland_test.cpp $WAYLAND/wire.cpp Output/tests/generated/wayland/protocol.cpp" ;;
	wayland_server) echo "tools/tests/wayland_server_test.cpp $WAYLAND/wire.cpp Output/tests/generated/wayland/protocol.cpp
		$(ls Src/user/wayland/server/*.cpp)" ;;
	*) echo "error: no host test $1 (one of: $TESTS)" >&2; exit 1 ;;
	esac
}

# c_sources_of NAME: its C files, compiled as C with c_flags_of NAME
c_sources_of() {
	case $1 in
	dns) echo "$MUSL/lookup_name.c $MUSL/res_mkquery.c $MUSL/dns_parse.c $MUSL/dn_expand.c tools/tests/dns_stubs.c" ;;
	wayland_server) echo "Output/tests/generated/wayland/xdg-shell-protocol.c" ;;
	malloc) echo "third_party/picolibc/libc/stdlib/qos-malloc.c" ;;
	esac
}

# (musl's: its glue header first, as libposix builds it, tools/build_lib.sh;
# the host C library's own <features.h>, and its <resolv.h> with musl's
# internal names from QOS's)
c_flags_of() {
	case $1 in
	dns) echo "-std=gnu99 -D_GNU_SOURCE -include third_party/musl/qos/musl_qos.h -include third_party/musl/qos/resolv.h
		-iquote third_party/musl/qos -I$MUSL" ;;
	malloc) echo "-std=gnu11 -DQOS_MALLOC_HOST_TEST -Itools/tests" ;;
	esac
}

# includes_of NAME: where its headers are
includes_of() {
	case $1 in
	netstack | tcp | tcp_connection) echo "-I$NETSTACK -ISrc/cpp/include" ;;
	telnet) echo "-ISrc/modules/netterm" ;;
	syslog) echo "-ISrc/user/libraries/syslog -ISrc/user/libraries/syslog/include -ISrc/cpp/include" ;;
	bindist) echo "-I$BINDIST/include -isystem third_party/sajson/include" ;;
	pkg) echo "-I$PKG -I$BINDIST/include -isystem third_party/sajson/include -isystem Output/tests/libsolv/include" ;;
	ubuntu) echo "-I$PKG/ubuntu -isystem Output/tests/libsolv/include" ;;
	malloc) echo "-Itools/tests" ;;
	names) echo "-ISrc/user/compat/posix" ;;
	sockets) echo "-ISrc/user/compat/posix -ISrc/cpp/include" ;;
	partitions | partition_editor | logical_sectors) echo "-I$ATA" ;;
	thermal) echo "-ISrc/modules/thermal -ISrc/cpp/include" ;;
	bce_firmware | bce_interrupts) echo "-ISrc/modules/bce" ;;
	config) echo "-ISrc/modules/startup -ISrc/modules/hotkeys -I$NETSTACK -ISrc/cpp/include" ;;
	sudod) echo "-ISrc/user -ISrc/cpp/include" ;;
	accounts) echo "-ISrc/modules/userenv -ISrc/cpp/include" ;;
	qos_fs) echo "-ISrc/cpp/include" ;;
	access) echo "-ISrc/modules/fs -ISrc/user/chmod -ISrc/cpp/include" ;;
	ext4_parts) echo "-ISrc/modules/fs -ISrc/cpp/include" ;;
	memory) echo "-ISrc/cpp/include" ;;
	hotkeys) echo "-ISrc/modules/hotkeys -ISrc/cpp/include" ;;
	hardware) echo "-ISrc/user/hardware -ISrc/cpp/include" ;;
	nvme) echo "-ISrc/modules/nvme" ;;
	installer) echo "-ISrc/user/installer -I$NETSTACK" ;;
	mounts_file) echo "-ISrc/user/mount" ;;
	mount_lines) echo "-ISrc/modules/fs -ISrc/cpp/include" ;;
	signing) echo "-ISrc/cpp/include" ;;
	report_descriptor | disk_interface) echo "-ISrc/modules/usb" ;;
	ftasklist_keys) echo "-ISrc/user/ftasklist" ;;
	key_sequences) echo "-ISrc/modules/channels -ISrc/cpp/include" ;;
	wayland | wayland_libwayland) echo "-I$WAYLAND -IOutput/tests/generated/wayland" ;;
	wayland_server) echo "-I$WAYLAND -ISrc/user/wayland/server -IOutput/tests/generated/wayland -ISrc/cpp/include" ;;
	esac
}

# libraries_of NAME: the build machine's libraries it links
libraries_of() {
	case $1 in
	wayland_libwayland | wayland_server) echo "-lwayland-client" ;;
	pkg) echo "Output/tests/libsolv/build/src/libsolv.a" ;;
	ubuntu) echo "Output/tests/libsolv/build/src/libsolv.a -lcrypto -lzstd -llzma -lz" ;;
	esac
}

# generate NAME: what its sources need generated first
generate() {
	case $1 in
	pkg | ubuntu)
		# libsolv (the port's sources: ./ports.sh libsolv unpacks them) built
		# for this machine, its core only, once
		solv_source=$(ls -d Output/ports/src/libsolv-* 2> /dev/null | tail -1)
		[ -n "$solv_source" ] || { echo "pkg: no libsolv sources: QOS_64=1 ./ports.sh libsolv first" >&2; exit 1; }
		if ! grep -qs "MULTI_SEMANTICS:BOOL=ON" Output/tests/libsolv/build/CMakeCache.txt; then
			cmake -S "$solv_source" -B Output/tests/libsolv/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER="$HOST_CC" \
				-DDISABLE_SHARED=ON -DENABLE_STATIC=ON -DMULTI_SEMANTICS=ON -DENABLE_ZLIB_COMPRESSION=OFF > /dev/null
			cmake --build Output/tests/libsolv/build --target libsolv > /dev/null
		fi
		mkdir -p Output/tests/libsolv/include/solv
		cp "$solv_source"/src/*.h Output/tests/libsolv/build/src/solvversion.h Output/tests/libsolv/include/solv/ ;;
	bce_firmware)
		mkdir -p Output/tests/generated
		python3 -I tools/bce_firmware.py third_party/bce/if_bcefw.h Output/tests/generated/bce.fw > /dev/null ;;
	wayland | wayland_libwayland | wayland_server)
		mkdir -p Output/tests/generated/wayland
		python3 tools/wayland_protocol.py Output/tests/generated/wayland/protocol.h Output/tests/generated/wayland/protocol.cpp \
			third_party/wayland/wayland.xml third_party/wayland/xdg-shell.xml
		if [ "$1" = wayland_server ]; then
			wayland-scanner client-header third_party/wayland/xdg-shell.xml Output/tests/generated/wayland/xdg-shell-client-protocol.h
			wayland-scanner private-code third_party/wayland/xdg-shell.xml Output/tests/generated/wayland/xdg-shell-protocol.c
		fi ;;
	esac
}

mkdir -p Output/tests
failed=0
for name in ${*:-$TESTS}; do
	if [ "$name" = api_docs ]; then
		# a script, not a program: its parsing's checks (what it makes, Output/mkdocs, is not kept)
		python3 -I tools/make_api_docs.py --self-test || failed=1
		continue
	fi
	generate "$name"
	sources=$(sources_of "$name")
	c_objects=""
	for c_source in $(c_sources_of "$name"); do
		c_object="Output/tests/${name}_$(basename "${c_source%.c}").o"
		# shellcheck disable=SC2046,SC2086
		"$HOST_CC" $C_FLAGS $(c_flags_of "$name") -c "$c_source" -o "$c_object"
		c_objects="$c_objects $c_object"
	done
	# shellcheck disable=SC2046,SC2086
	"$HOST_CXX" $FLAGS $(includes_of "$name") $sources $c_objects -o "Output/tests/$name" -Wl,-rpath,"$HOST_LIB" $(libraries_of "$name")
	"Output/tests/$name" || failed=1
done
exit $failed
