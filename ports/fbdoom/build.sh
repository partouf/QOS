#!/usr/bin/env bash
# Doom for bin/linux, with sound (Docs/LinuxGraphics.md): fbDOOM, with the music
# and the OPL2 emulator of Chocolate Doom, which it came from, and
# i_sound_oss.c (effects and music to /dev/dsp). A static Linux program, 32-bit
# (QOS_64=1: 64-bit, for the 64-bit image's bin/linux; QOS_CPU=e350 as well:
# for the E-350 only, -march=btver1, as QOS_CPU in tools/build_lib.sh):
#   ports/fbdoom/build.sh [DIRECTORY]	-> DIRECTORY/fbdoom (Output/ports/fbdoom, Output/ports/fbdoom64,
#					   Output/ports/fbdoom64-e350)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# QOS's compiler (gcc next to CXX, else gcc 16.2), with the build machine's
# glibc; C17, as it was written for (in C23 its boolean's false is a keyword)
gxx=${CXX:-/opt/compiler-explorer/gcc-16.2.0/bin/g++}
gcc=${gxx%g++}gcc
if [ "${QOS_64:-0}" = 1 ]; then
	to=${1:-$here/../../Output/ports/fbdoom64}
	compiler="$gcc -std=gnu17"
else
	to=${1:-$here/../../Output/ports/fbdoom}
	compiler="$gcc -std=gnu17 -m32"
fi
case "${QOS_CPU:-}" in
"") ;;
e350) to=${1:-$to-e350}; compiler="$compiler -march=btver1 -mtune=btver1" ;;
*) echo "QOS_CPU=$QOS_CPU: known is e350" >&2; exit 1 ;;
esac
mkdir -p "$to"
cd "$to"
if [ ! -d fbDOOM ]; then
	git clone -q https://github.com/maximevince/fbDOOM.git
	git -C fbDOOM checkout -q e52885f
	git -C fbDOOM apply "$here/fbdoom.patch"
	git -c advice.detachedHead=false clone -q --depth 1 -b chocolate-doom-2.2.1 https://github.com/chocolate-doom/chocolate-doom.git
	git -C chocolate-doom apply "$here/chocolate-doom.patch"
fi
cp chocolate-doom/opl/{dbopl.c,dbopl.h,opl.h,opl_queue.c,opl_queue.h} \
	chocolate-doom/src/{i_oplmusic.c,midifile.c,midifile.h,mus2mid.c,mus2mid.h} "$here/i_sound_oss.c" fbDOOM/fbdoom/
make -C fbDOOM/fbdoom NOSDL=1 CC="$compiler" LDFLAGS="-Wl,--gc-sections -static" > make.log 2>&1 || { tail -20 make.log; exit 1; }
strip -o fbdoom fbDOOM/fbdoom/fbdoom
ls -l fbdoom
