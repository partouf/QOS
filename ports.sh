#!/bin/sh
# Build third-party libraries ("ports") for QOS programs, on request: not
# part of compile.sh or build.sh.
#
#   ./ports.sh NAME...              download (if not there yet), check,
#                                   unpack, build and install each port
#   ./ports.sh --libraries NAME...  the same, and put the port's shared
#                                   libraries into lib/ on Output/qos.img
#                                   and floppy.img (where they fit)
#   ./ports.sh --programs NAME...   the same, and its programs into bin/
#                                   as well
#   ./ports.sh --list               the ports there are (ports/*.sh)
#
# A port is built with its own build: CMake with QOS's toolchain
# (cmake/qos-toolchain.cmake), or the port's own commands (OpenSSL's
# Configure and make), in Output/ports/build/NAME, and installed
# into the sysroot of programs, Output/picolibc/usr: its headers next to
# the C library's, its libraries in usr/lib. A program then uses it as on
# any system: #include <zlib.h>, target_link_libraries(NAME PRIVATE z)
# or find_package(ZLIB). Needs a full build first (./compile.sh: the
# C library, the runtime, the images). After ./clean.sh, or when picolibc
# is rebuilt, install the ports again.
#
# Downloads go to Output/ports/downloads (PORTS_DOWNLOADS=dir for
# another, e.g. one kept across ./clean.sh); a file already there is used
# as it is, after its SHA-256 is checked, so a port can be built offline
# by putting its archive there.
#
# A port is ports/NAME.sh, sourced by this script. It sets
#   PORT_VERSION   the version
#   PORT_URL       where its source archive (.tar.gz) is
#   PORT_SHA256    the archive's SHA-256
#   PORT_SOURCE    the directory the archive unpacks to
#   PORT_OPTIONS   options for CMake's configure (-D...)
#   PORT_TARGETS   the CMake targets to build (empty: all)
#   PORT_PROGRAMS  for --programs: TARGET:NAME pairs, the target's
#                  executable put as bin/NAME
#   PORT_LIBRARIES for --libraries: the shared libraries it installs into
#                  the sysroot's usr/lib, put as lib/NAME
# and, for a port that isn't built with CMake, a function
#   port_build_custom  run in the build directory instead of CMake's
#                  configure, build and install; it gets PORT_SOURCE_DIR,
#                  PORT_BUILD_DIR and PORT_PREFIX (absolute: the sources,
#                  the build directory, the sysroot's usr), QOS_GCC (the C
#                  compiler), QOS_SYSROOT, QOS_ROOT and JOBS
set -e

cd "$(dirname "$0")"
. tools/build_lib.sh

PORTS_DOWNLOADS=${PORTS_DOWNLOADS:-Output/ports/downloads}
SYSROOT=Output/picolibc

usage() {
	sed -n '2,/^set -e/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'
	exit 2
}

# port_download NAME: the port's archive in PORTS_DOWNLOADS, checked
port_download() {
	archive="$PORTS_DOWNLOADS/$(basename "$PORT_URL")"
	mkdir -p "$PORTS_DOWNLOADS"
	if [ ! -f "$archive" ]; then
		echo "  downloading $PORT_URL"
		curl -fsSL -o "$archive.part" "$PORT_URL" || { echo "error: download of $1 failed" >&2; exit 1; }
		mv "$archive.part" "$archive"
	fi
	sum=$(sha256sum "$archive" | cut -d' ' -f1)
	if [ "$sum" != "$PORT_SHA256" ]; then
		echo "error: $archive has SHA-256 $sum, expected $PORT_SHA256" >&2
		echo "       (a broken or changed download: remove it and run again)" >&2
		exit 1
	fi
}

# port_build NAME: unpacked into Output/ports/src, built in
# Output/ports/build/NAME, installed into the sysroot
port_build() {
	mkdir -p Output/ports/src
	if [ ! -d "Output/ports/src/$PORT_SOURCE" ]; then
		tar -xzf "$archive" -C Output/ports/src
	fi
	log="Output/ports/$1.log"
	if command -v port_build_custom > /dev/null; then
		mkdir -p "Output/ports/build/$1"
		# shellcheck disable=SC2030,SC2031
		( PORT_SOURCE_DIR="$ROOT/Output/ports/src/$PORT_SOURCE" PORT_BUILD_DIR="$ROOT/Output/ports/build/$1" \
			PORT_PREFIX="$ROOT/$SYSROOT/usr" QOS_GCC="${CXX%g++}gcc" QOS_SYSROOT="$ROOT/$SYSROOT" QOS_ROOT="$ROOT" \
			JOBS=$(nproc 2> /dev/null || echo 4)
			export PORT_SOURCE_DIR PORT_BUILD_DIR PORT_PREFIX QOS_GCC QOS_SYSROOT QOS_ROOT JOBS
			cd "$PORT_BUILD_DIR" && port_build_custom ) > "$log" 2>&1 \
			|| { tail -30 "$log" >&2; echo "error: $1 failed, see $log" >&2; exit 1; }
		echo "  installed into $SYSROOT/usr (log: $log)"
		return
	fi
	# shellcheck disable=SC2086
	{ $CMAKE -S "Output/ports/src/$PORT_SOURCE" -B "Output/ports/build/$1" -G Ninja \
		-DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/qos-toolchain.cmake" -DCMAKE_BUILD_TYPE=Release \
		-DCMAKE_CXX_COMPILER="$CXX" -DCMAKE_C_COMPILER="${CXX%g++}gcc" \
		-DCMAKE_INSTALL_PREFIX="$ROOT/$SYSROOT/usr" $PORT_OPTIONS \
		&& $CMAKE --build "Output/ports/build/$1" ${PORT_TARGETS:+--target $PORT_TARGETS} \
		&& $CMAKE --install "Output/ports/build/$1"; } > "$log" 2>&1 \
		|| { tail -30 "$log" >&2; echo "error: $1 failed, see $log" >&2; exit 1; }
	echo "  installed into $SYSROOT/usr (log: $log)"
}

# port_put_programs NAME: PORT_PROGRAMS onto both images
port_put_programs() {
	for pair in $PORT_PROGRAMS; do
		target=${pair%%:*}
		name=${pair#*:}
		executable=$(find "Output/ports/build/$1" -type f -name "$target" | head -1)
		if [ -z "$executable" ]; then
			echo "error: $1 built no $target" >&2
			exit 1
		fi
		cp "$executable" "Output/$name.elf"
		store_elf "$name"
		echo "  bin/$name:"
		image_put Output/qos.img "bin/$name" "$name" -x --grow
		image_put Output/floppy.img "bin/$name" "$name" -x
	done
}

# port_put_libraries NAME: PORT_LIBRARIES into lib/ on both images;
# floppy.img only where they fit
port_put_libraries() {
	for image in Output/qos.img Output/floppy.img; do
		"$QOSFS" "$image" ls lib > /dev/null 2>&1 || qosfs_run "$image" mkdir lib
	done
	for library in $PORT_LIBRARIES; do
		echo "  lib/$library:"
		qosfs_run Output/qos.img put --grow "$SYSROOT/usr/lib/$library" "lib/$library"
		"$QOSFS" Output/floppy.img put "$SYSROOT/usr/lib/$library" "lib/$library" > /dev/null 2>&1 \
			|| echo "  (not on floppy.img: no room)"
	done
}

with_programs=""
with_libraries=""
names=""
for argument in "$@"; do
	case $argument in
	--programs) with_programs=1; with_libraries=1 ;;
	--libraries) with_libraries=1 ;;
	--list)
		for recipe in ports/*.sh; do
			name=$(basename "$recipe" .sh)
			version=$(sed -n 's/^PORT_VERSION=//p' "$recipe")
			echo "$name $version"
		done
		exit 0
		;;
	-*) usage ;;
	*) names="$names $argument" ;;
	esac
done
[ -n "$names" ] || usage
for name in $names; do
	[ -f "ports/$name.sh" ] || { echo "error: no port $name (ports/$name.sh)" >&2; exit 1; }
done
for file in "$SYSROOT/usr/lib/libc.a" Output/libqosrt.a Output/libposix.a Output/qos.img Output/floppy.img; do
	[ -f "$file" ] || { echo "error: no $file: run ./compile.sh once first" >&2; exit 1; }
done

for name in $names; do
	PORT_VERSION="" PORT_URL="" PORT_SHA256="" PORT_SOURCE="" PORT_OPTIONS="" PORT_TARGETS="" PORT_PROGRAMS="" PORT_LIBRARIES=""
	unset -f port_build_custom
	# shellcheck disable=SC1090
	. "ports/$name.sh"
	echo "Port $name $PORT_VERSION"
	port_download "$name"
	port_build "$name"
	if [ -n "$with_libraries" ] && [ -n "$PORT_LIBRARIES" ]; then
		port_put_libraries "$name"
	fi
	if [ -n "$with_programs" ] && [ -n "$PORT_PROGRAMS" ]; then
		port_put_programs "$name"
	fi
done
