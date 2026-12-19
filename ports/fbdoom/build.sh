#!/usr/bin/env bash
# Doom for bin/linux, with sound (Docs/LinuxGraphics.md): fbDOOM, with the music
# and the OPL2 emulator of Chocolate Doom, which it came from, and
# i_sound_oss.c (effects and music to /dev/dsp). A static Linux program, 32-bit
# (QOS_64=1: 64-bit, for the 64-bit image's bin/linux):
#   ports/fbdoom/build.sh [DIRECTORY]	-> DIRECTORY/fbdoom (Output/ports/fbdoom, Output/ports/fbdoom64)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
if [ "${QOS_64:-0}" = 1 ]; then
	to=${1:-$here/../../Output/ports/fbdoom64}
	compiler="gcc"
else
	to=${1:-$here/../../Output/ports/fbdoom}
	compiler="gcc -m32"
fi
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
