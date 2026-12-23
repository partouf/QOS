#!/bin/sh
# render_acid.sh NAME: NetSurf shows share/netsurf/acid/NAME.html in QEMU;
# the face's area goes to Output/ports/netsurf/acid/out/NAME.png (twice
# as big). The pages are on the test disk already (from acidtests.org);
# FRAG='#top' for acid2, compared with acid/ref_cut.png
cd "$(dirname "$0")/../.."
N=Output/ports/netsurf
I="Output/test64-e350.img@@$((65536*512))"
mkdir -p $N/acid/out
: > $N/empty
mcopy -o -i "$I" $N/empty ::/ns.err
SMP=2 SHARING=only WAIT=${WAIT:-12} ARGS="${V:+\"-v\",}\"file:///data/share/netsurf/acid/$1.html${FRAG}\"" timeout 29 ports/netsurf/drive.sh >/dev/null 2>&1
convert $N/shot.png -crop 400x300+0+30 -scale 200% $N/acid/out/$1.png
