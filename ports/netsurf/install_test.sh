#!/bin/sh
# Puts the NetSurf just built onto the E-350 test disk (bin/netsurf); QEMU
# must not be running on it
cd "$(dirname "$0")/../.."
N=Output/ports/netsurf
I="Output/test64-e350.img@@$((65536*512))"
strip -o $N/nsfb.stripped $N/src/netsurf-release-3.11/nsfb && mcopy -o -i "$I" $N/nsfb.stripped ::/bin/netsurf && python3 -I tools/fat_mark_executable.py "$I" bin >/dev/null
