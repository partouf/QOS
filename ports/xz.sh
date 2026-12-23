# XZ Utils (https://tukaani.org/xz/, 0BSD): liblzma (static, in the
# sysroot, for the port libarchive: tar reads and writes .tar.xz) and the
# xz program as data/bin/xz (--programs; xz -d, xz -l, xz -k; no unxz or
# xzcat names: xz -d, xz -dc). Release 5.8.5 from the project's GitHub,
# its signature checked (Lasse Collin's key, 3690C240CE51B4670D30AD1C38EE757D69184620).
# Single-threaded (XZ_THREADS=no), no translations, no sandbox, no scripts
# (xzgrep, xzdiff: they need a POSIX shell with more than QOS's sh).
# ports/xz/qos.cmake: AT&T syntax for its inline assembly, no LTO.
PORT_VERSION=5.8.5
PORT_URL=https://github.com/tukaani-project/xz/releases/download/v5.8.5/xz-5.8.5.tar.gz
PORT_SHA256=7393bd41ebac79c9817547f27b599a55db5574978f5902453f5a9e6665fec789
PORT_SOURCE=xz-5.8.5
PORT_OPTIONS="-DBUILD_SHARED_LIBS=OFF -DXZ_THREADS=no -DXZ_NLS=OFF -DXZ_SANDBOX=no -DXZ_TOOL_XZ=ON -DXZ_TOOL_XZDEC=OFF
	-DXZ_TOOL_LZMADEC=OFF -DXZ_TOOL_LZMAINFO=OFF -DXZ_TOOL_SCRIPTS=OFF -DXZ_TOOL_SYMLINKS=OFF -DXZ_TOOL_SYMLINKS_LZMA=OFF
	-DXZ_DOC=OFF -DBUILD_TESTING=OFF -DCMAKE_PROJECT_xz_INCLUDE=$ROOT/ports/xz/qos.cmake"
PORT_PROGRAMS="xz:data/bin/xz"
