#!/usr/bin/env bash
# BusyBox for bin/linux (Docs/LinuxPrograms.md): a static Linux program with
# glibc, BusyBox's default configuration without tc (it doesn't build
# against newer kernel headers), reading in pieces of 64KB as Ubuntu's
# (COPYBUF_KB: the default 4KB makes md5sum and the like twice as slow
# here, each read a system call through bin/linux). 32-bit (QOS_64=1: 64-bit, for the 64-bit
# image's bin/linux; QOS_CPU=e350 as well: for the E-350 only,
# -march=btver1, as QOS_CPU in tools/build_lib.sh). The generic builds may
# as well be Ubuntu's busybox-static (apt-get download).
#   ports/busybox/build.sh [DIRECTORY]	-> DIRECTORY/busybox (Output/ports/busybox,
#					   busybox64, busybox64-e350)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# QOS's compiler (gcc next to CXX, else gcc 16.2), with the build machine's glibc
gxx=${CXX:-/opt/compiler-explorer/gcc-16.2.0/bin/g++}
gcc=${gxx%g++}gcc
version=1.36.1
sha256=b8cc24c9574d809e7279c3be349795c5d5ceb6fdf19ca709f80cde50e47de314
if [ "${QOS_64:-0}" = 1 ]; then
	to=${1:-$here/../../Output/ports/busybox64}
	width=""
else
	to=${1:-$here/../../Output/ports/busybox}
	width="-m32"
fi
cpu=""
case "${QOS_CPU:-}" in
"") ;;
e350) to=${1:-$to-e350}; cpu="-march=btver1 -mtune=btver1" ;;
*) echo "QOS_CPU=$QOS_CPU: known is e350" >&2; exit 1 ;;
esac
mkdir -p "$to"
cd "$to"
archive=busybox-$version.tar.bz2
[ -f "$archive" ] || curl -sSfLO "https://busybox.net/downloads/$archive"
echo "$sha256  $archive" | sha256sum -c --quiet
if [ ! -d "busybox-$version" ]; then
	tar xjf "$archive"
fi
cd "busybox-$version"
make CC="$gcc" HOSTCC="$gcc" defconfig > /dev/null
sed -i -e 's/^# CONFIG_STATIC is not set/CONFIG_STATIC=y/' -e 's/^CONFIG_TC=y/# CONFIG_TC is not set/' \
	-e 's/^CONFIG_FEATURE_COPYBUF_KB=.*/CONFIG_FEATURE_COPYBUF_KB=64/' \
	-e "s/^CONFIG_EXTRA_CFLAGS=.*/CONFIG_EXTRA_CFLAGS=\"$width $cpu\"/" -e "s/^CONFIG_EXTRA_LDFLAGS=.*/CONFIG_EXTRA_LDFLAGS=\"$width\"/" .config
make CC="$gcc" HOSTCC="$gcc" oldconfig < /dev/null > /dev/null
make -j"$(nproc)" CC="$gcc" HOSTCC="$gcc" busybox > ../make.log 2>&1 || { tail -20 ../make.log; exit 1; }
strip -o ../busybox busybox_unstripped
ls -l ../busybox
