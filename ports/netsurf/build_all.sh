#!/bin/bash
# Rebuilds NetSurf's libraries and NetSurf from scratch with the flags of
# env.sh (make -B), then strips the browser; one long run
set -e
N=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)/Output/ports/netsurf
source "$(dirname "${BASH_SOURCE[0]}")/env.sh"
cd $S/libutf8proc-2.4.0
make -B CC="$CC" CFLAGS="-O3" AR=ar libutf8proc.a
cp libutf8proc.a $P/lib/
# libnspsl's table as it ships: remaking it downloads the list again and
# needs Perl's IDNA::Punycode
(cd $S/libnspsl-release-0.1.7 && $NSMAKE -B -o src/psl.inc -o public_suffix_list.dat install)
# libparserutils with its own decoders (ISO-8859-x, Windows code pages,
# UTF-16): the toolchain's iconv only does UTF-8 (pages: BadEncoding)
(cd $S/libparserutils-release-0.2.5 && CFLAGS="$CFLAGS -DWITHOUT_ICONV_FILTER" $NSMAKE -B install)
for d in libwapcaplet-release-0.4.3 libhubbub-release-0.3.8 libnsutils-release-0.1.1 libnsbmp-release-0.1.7 libnsgif-release-1.0.0 libcss-release-0.9.2 libnsfb-release-0.2.2; do
	(cd $S/$d && $NSMAKE -B install)
done
# libdom with its XML binding (expat: QOS_64=1 QOS_CPU=e350 ./ports.sh
# expat), for libsvgtiny
(cd $S/libdom-release-0.4.2 && $NSMAKE -B WITH_EXPAT_BINDING=yes install)
(cd $S/libsvgtiny-release-0.1.8 && $NSMAKE -B install)
cd $S/netsurf-release-3.11
$NSMAKE $NS_OPTIONS -B
$NSMAKE $NS_OPTIONS
cd $N
strip -o nsfb.stripped $S/netsurf-release-3.11/nsfb
ls -la nsfb.stripped
