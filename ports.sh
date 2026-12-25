#!/bin/sh
# Build third-party libraries ("ports") for QOS programs, on request: not
# part of compile.sh or build.sh.
#
#   ./ports.sh NAME...              download (if not there yet), check,
#                                   unpack, build and install each port,
#                                   and put its shared libraries into lib/
#                                   on Output/qos.img (compile.sh puts them
#                                   back on the new image it makes)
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
#   PORT_URL       where its source archive (.tar.gz or .tar.xz) is
#   PORT_SHA256    the archive's SHA-256
#   PORT_SOURCE    the directory the archive unpacks to
#   PORT_OPTIONS   options for CMake's configure (-D...)
#   PORT_TARGETS   the CMake targets to build (empty: all)
#   PORT_PROGRAMS  for --programs: TARGET:NAME pairs, the target's
#                  executable put as bin/NAME (NAME with a directory,
#                  test/curl: there; data/bin/nginx: in bin/ on the data
#                  partition)
#   PORT_TEST_DATA FROM:PATH pairs (test/PATH, data/PATH): files for them, put
#                  onto the test disk by tools/make_test_disk.sh (FROM in the
#                  unpacked sources, or ports/... in QOS's tree)
#   PORT_LIBRARIES the shared libraries it installs into the sysroot's
#                  usr/lib, put as lib/NAME
#   PORT_PACKAGE   set for a port that is no library but a package's staged
#                  files (Docs/Packages.md; nodejs): nothing goes into the
#                  sysroot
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
# QOS_64=1: for the 64-bit image (Docs/LongMode.md): its sysroot
# (Output/x86_64/picolibc), its own build directories (Output/ports/build64),
# Output/qos64.img; the sources are unpacked once for both
SYSROOT=$OUT/picolibc
if [ "$QOS_64" = 1 ]; then PORT_BUILDS=Output/ports/build64; PORT_LOGS=Output/ports/x86_64; else PORT_BUILDS=Output/ports/build; PORT_LOGS=Output/ports; fi
# QOS_CPU=e350: for that processor only (tools/build_lib.sh), in build
# directories of their own
if [ -n "$QOS_CPU" ]; then PORT_BUILDS=$PORT_BUILDS-$QOS_CPU; PORT_LOGS=Output/ports/$QOS_ARCH-$QOS_CPU; fi
# What recipes with their own build use: QOS's compilers of this width, and
# the flags for building with the plain gcc
QOS_CC=$ROOT/$OUT/toolchain/bin/$QOS_ARCH-qos-gcc
QOS_CXX=$ROOT/$OUT/toolchain/bin/$QOS_ARCH-qos-g++
if [ "$QOS_64" = 1 ]; then QOS_WIDTH_FLAGS="-m64 -march=x86-64"; else QOS_WIDTH_FLAGS="-m32 -march=i686 -mpreferred-stack-boundary=2"; fi
if [ -n "$CPU_FLAGS" ]; then QOS_WIDTH_FLAGS=$(echo "$QOS_WIDTH_FLAGS" | sed "s/-march=[a-z0-9-]*/$CPU_FLAGS/"); fi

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
		tar -xf "$archive" -C Output/ports/src	# .tar.gz or .tar.xz: tar sees which
	fi
	mkdir -p "$PORT_LOGS"
	log="$PORT_LOGS/$1.log"
	make_toolchain	# QOS's compilers, which the CMake toolchain uses
	# CMake keeps the compilers and flags it was first configured with: anew
	# when the toolchain changed since (ninja then compiles everything again)
	cache="$PORT_BUILDS/$1/CMakeCache.txt"
	if [ -f "$cache" ] && { [ cmake/qos-toolchain.cmake -nt "$cache" ] || [ "$OUT/toolchain/qos.specs" -nt "$cache" ]; }; then
		rm "$cache"
	fi
	if command -v port_build_custom > /dev/null; then
		mkdir -p "$PORT_BUILDS/$1"
		# shellcheck disable=SC2030,SC2031
		( PORT_SOURCE_DIR="$ROOT/Output/ports/src/$PORT_SOURCE" PORT_BUILD_DIR="$ROOT/$PORT_BUILDS/$1" \
			PORT_PREFIX="$ROOT/$SYSROOT/usr" QOS_GCC="${CXX%g++}gcc" QOS_SYSROOT="$ROOT/$SYSROOT" QOS_ROOT="$ROOT" \
			QOS_OUTPUT="$ROOT/$OUT" JOBS=$(nproc 2> /dev/null || echo 4)
			export PORT_SOURCE_DIR PORT_BUILD_DIR PORT_PREFIX QOS_GCC QOS_SYSROOT QOS_ROOT QOS_OUTPUT JOBS \
				QOS_ARCH QOS_CC QOS_CXX QOS_WIDTH_FLAGS
			cd "$PORT_BUILD_DIR" && port_build_custom ) > "$log" 2>&1 \
			|| { tail -30 "$log" >&2; echo "error: $1 failed, see $log" >&2; exit 1; }
		if [ -n "$PORT_PACKAGE" ]; then
			echo "  staged: ${PKG_STAGE:-Output/ports/pkg/ports-stage}/$PORT_PACKAGE (log: $log)"
		else
			echo "  installed into $SYSROOT/usr (log: $log)"
		fi
		return
	fi
	# shellcheck disable=SC2086
	{ $CMAKE -S "Output/ports/src/$PORT_SOURCE" -B "$PORT_BUILDS/$1" -G Ninja \
		-DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/qos-toolchain.cmake" -DCMAKE_BUILD_TYPE=Release \
		-DQOS_OUTPUT="$ROOT/$OUT" -DQOS_ARCH=$QOS_ARCH \
		-DCMAKE_INSTALL_PREFIX="$ROOT/$SYSROOT/usr" $PORT_OPTIONS \
		&& $CMAKE --build "$PORT_BUILDS/$1" ${PORT_TARGETS:+--target $PORT_TARGETS} \
		&& $CMAKE --install "$PORT_BUILDS/$1"; } > "$log" 2>&1 \
		|| { tail -30 "$log" >&2; echo "error: $1 failed, see $log" >&2; exit 1; }
	echo "  installed into $SYSROOT/usr (log: $log)"
}

# port_put_programs NAME: PORT_PROGRAMS onto the image
port_put_programs() {
	for pair in $PORT_PROGRAMS; do
		target=${pair%%:*}
		path=${pair#*:}
		case $path in */*) ;; *) path="bin/$path" ;; esac	# a NAME alone goes to bin/
		name=${path##*/}
		executable=$(find "$PORT_BUILDS/$1" -type f -name "$target" | head -1)
		if [ -z "$executable" ]; then
			echo "error: $1 built no $target" >&2
			exit 1
		fi
		cp "$executable" "$OUT/$name.elf"
		store_elf "$name"
		case $path in
		test/* | data/*) echo "  $path: on the test disk (tools/make_test_disk.sh)" ;;	# never on the QOS volume
		*) echo "  $path:"; image_put "$IMAGE" "$path" "$name" -x -g 4 --grow ;;
		esac
	done
}

with_programs=""
names=""
for argument in "$@"; do
	case $argument in
	--programs) with_programs=1 ;;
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
for file in "$SYSROOT/usr/lib/libc.a" "$OUT/libqosrt.a" "$OUT/libposix.a" "$IMAGE"; do
	[ -f "$file" ] || { echo "error: no $file: run ./compile.sh once first (QOS_64=1: QOS_64=1 ./build.sh programs)" >&2; exit 1; }
done

for name in $names; do
	PORT_VERSION="" PORT_URL="" PORT_SHA256="" PORT_SOURCE="" PORT_OPTIONS="" PORT_TARGETS="" PORT_PROGRAMS="" PORT_LIBRARIES="" PORT_TEST_DATA="" PORT_PACKAGE=""
	unset -f port_build_custom
	# shellcheck disable=SC1090
	. "ports/$name.sh"
	echo "Port $name $PORT_VERSION"
	port_download "$name"
	port_build "$name"
	if [ -n "$PORT_LIBRARIES" ]; then
		library_files=""
		for library in $PORT_LIBRARIES; do
			library_files="$library_files $SYSROOT/usr/lib/$library"
		done
		# shellcheck disable=SC2086
		put_libraries $library_files
	fi
	if [ -n "$with_programs" ] && [ -n "$PORT_PROGRAMS" ]; then
		port_put_programs "$name"
		keep_room
	fi
done
