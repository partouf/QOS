#!/bin/sh
# What dynamic Linux programs need in /data/linux (Docs/LinuxPrograms.md),
# staged as two packages (Docs/Packages.md): linux-runtime (the loader and
# glibc) and linux-gcc-runtime (libstdc++, libgcc_s, libatomic), Ubuntu
# 24.04's own files. Each is signed: a program signed for a JIT (Node,
# ports/nodejs.sh) loads no others (Docs/Signing.md).
#   ports/linux-runtime/build.sh	-> Output/ports/pkg/ports-stage/linux-runtime
#					   and linux-gcc-runtime (PKG_STAGE=directory: in there)
# then tools/pkg_publish.py with
#   linux-runtime 2.39 DIRECTORY --revision 1
#   linux-gcc-runtime 14.2.0 DIRECTORY --revision 1
# The packages come from Launchpad, which keeps versions that Ubuntu's
# archive has replaced; checked against the SHA-256 here.
set -e
cd "$(dirname "$0")/../.."
. tools/build_lib.sh

DOWNLOADS=${PORTS_DOWNLOADS:-Output/ports/downloads}
STAGE=${PKG_STAGE:-Output/ports/pkg/ports-stage}
WORK=Output/ports/linux-runtime
LIBRARIES_IN=usr/lib/x86_64-linux-gnu
GLIBC=2.39-0ubuntu8.13
GCC=14.2.0-4ubuntu2~24.04.2

# unpack PACKAGE VERSION SHA256: into $WORK/PACKAGE-VERSION
unpack() {
	file=$1_$2_amd64.deb
	mkdir -p "$DOWNLOADS"
	if [ ! -f "$DOWNLOADS/$file" ]; then
		echo "  downloading $file"
		curl -fsSL -o "$DOWNLOADS/$file.part" "https://launchpad.net/ubuntu/+archive/primary/+files/$file"
		mv "$DOWNLOADS/$file.part" "$DOWNLOADS/$file"
	fi
	echo "$3  $DOWNLOADS/$file" | sha256sum -c --quiet - || { echo "error: $DOWNLOADS/$file isn't the expected one" >&2; exit 1; }
	mkdir -p "$WORK/$1-$2"
	dpkg-deb -x "$DOWNLOADS/$file" "$WORK/$1-$2"
}

# stage NAME COPYRIGHT: $WORK/stage, signed, as the package NAME
stage() {
	mkdir -p "$WORK/stage/share/doc/$1" "$STAGE"
	cp "$2" "$WORK/stage/share/doc/$1/COPYRIGHT"
	cp "ports/linux-runtime/$1.source" "$WORK/stage/share/doc/$1/SOURCE"
	cp "ports/linux-runtime/$1.json" "$WORK/stage/pkginfo.json"
	has_signing
	find "$WORK/stage/system" -type f -exec "$QOSSIGN" sign "$DEVELOPMENT_KEY" {} +
	rm -rf "${STAGE:?}/$1"
	mv "$WORK/stage" "$STAGE/$1"
	echo "  $STAGE/$1"
}

LIB=system/data/linux/lib/x86_64-linux-gnu
rm -rf Output/ports/linux-runtime/stage

unpack libc6 "$GLIBC" e6fe66bfd5bbb40043020611458689937464965f928832128bb952deb6c4e37f
from=$WORK/libc6-$GLIBC
mkdir -p "$WORK/stage/$LIB" "$WORK/stage/system/data/linux/lib64"
cp -L "$from/$LIBRARIES_IN/ld-linux-x86-64.so.2" "$WORK/stage/system/data/linux/lib64/"
for library in libanl.so.1 libc.so.6 libdl.so.2 libm.so.6 libmvec.so.1 libnss_dns.so.2 libnss_files.so.2 libpthread.so.0 \
	libresolv.so.2 librt.so.1 libutil.so.1; do
	cp -L "$from/$LIBRARIES_IN/$library" "$WORK/stage/$LIB/"
done
stage linux-runtime "$from/usr/share/doc/libc6/copyright"

unpack libstdc++6 "$GCC" 6bbdae98df0b6ecaa52f552a6c09669f9b36421fa7f1062b364b08eef4caf82d
unpack libgcc-s1 "$GCC" 7f73898296df2842701361260233d9938c7d3b4a8bbdf358db315ad7f156f193
unpack libatomic1 "$GCC" a03c174318368723a3fe1d0425af58f823e87faf8a34570f098c18314317adf3
mkdir -p "$WORK/stage/$LIB"
cp -L "$WORK/libstdc++6-$GCC/$LIBRARIES_IN/libstdc++.so.6" "$WORK/libgcc-s1-$GCC/$LIBRARIES_IN/libgcc_s.so.1" \
	"$WORK/libatomic1-$GCC/$LIBRARIES_IN/libatomic.so.1" "$WORK/stage/$LIB/"
unpack gcc-14-base "$GCC" 321fb3847214e0995bd59b833993bc6295cf9c9019eaeb09d31b540e12c7c69a
stage linux-gcc-runtime "$WORK/gcc-14-base-$GCC/usr/share/doc/gcc-14-base/copyright"
