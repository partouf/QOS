#!/bin/sh
# What clang and ld.lld need on QOS (Docs/Compiler.md), as a tree for the
# FAT32 data partition, mounted at /data: Output/ports/llvm-qos/data.
#
#   bin/clang, clang++, ld.lld     the programs (copies: FAT has no links)
#   bin/x86_64-pc-qos-clang.cfg    the driver's default configuration
#   bin/x86_64-pc-qos-clang++.cfg  (found next to the program): the
#                                  sysroot, lld, QOS's include directories
#   lib/clang/N/include            clang's own headers (stddef.h, ...)
#   qos/                           the sysroot (--sysroot=/data/qos):
#     usr/include                  picolibc's headers and the ports'
#     usr/lib                      libc.so (a linker script: QOS's C
#                                  library, as tools/make_toolchain.sh's,
#                                  with paths in the sysroot), libpthread,
#                                  libstdc++ (the port libstdcxx), libgcc,
#                                  libm, user.ld, the modules' import
#                                  libraries (lib*.so), and in qos/ the
#                                  archives the script names
#     usr/lib/imports              the import libraries by their sonames
#                                  (fs, channels: what DT_NEEDED names),
#                                  for -rpath-link
#     include/...                  QOS's own include directories, in the
#                                  order its compilers search them
#     c++/V                        gcc's libstdc++ headers
set -e
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
BUILD=$ROOT/Output/ports/llvm-qos
OUTPUT=$ROOT/Output/x86_64
DATA=$BUILD/data
GCC=${GCC:-/opt/compiler-explorer/gcc-16.2.0}
GCC_VERSION=$("$GCC/bin/g++" -dumpversion)
CLANG_VERSION=$(ls "$BUILD/lib/clang")
STRIP=${STRIP:-strip}

mkdir -p "$DATA/bin" "$DATA/lib/clang/$CLANG_VERSION" "$DATA/qos/usr/lib/qos" "$DATA/qos/usr/lib/imports" \
	"$DATA/qos/include" "$DATA/qos/c++"

# the programs, without their symbols
"$STRIP" --strip-all -o "$DATA/bin/clang" "$BUILD/bin/clang"
cp "$DATA/bin/clang" "$DATA/bin/clang++"
"$STRIP" --strip-all -o "$DATA/bin/ld.lld" "$BUILD/bin/lld"
rm -rf "$DATA/lib/clang/$CLANG_VERSION/include"
cp -r "$BUILD/lib/clang/$CLANG_VERSION/include" "$DATA/lib/clang/$CLANG_VERSION/include"

# headers
rm -rf "$DATA/qos/usr/include" "$DATA/qos/include" "$DATA/qos/c++"
mkdir -p "$DATA/qos/include" "$DATA/qos/c++"
cp -rL "$OUTPUT/picolibc/usr/include" "$DATA/qos/usr/include"
for pair in runtime:Src/user/runtime/include posix:Src/user/compat/posix/include \
	picolibc:Src/user/compat/picolibc/include gnu:Src/user/compat/gnu/include \
	libstdc++:third_party/libstdc++ cpp:Src/cpp/include fmt:third_party/fmt/include; do
	cp -rL "$ROOT/${pair#*:}" "$DATA/qos/include/${pair%%:*}"
done
rm -f "$DATA/qos/include/libstdc++/"*.md "$DATA/qos/include/libstdc++/COPYING"*
cp -rL "$GCC/include/c++/$GCC_VERSION" "$DATA/qos/c++/$GCC_VERSION"
rm -rf "$DATA/qos/c++/$GCC_VERSION/x86_64-linux-gnu/32"

# libraries
lib=$DATA/qos/usr/lib
cp "$OUTPUT/libqosrt.a" "$OUTPUT/libposix.a" "$OUTPUT/libssp_nonshared.a" "$OUTPUT/picolibc/usr/lib/libc.a" "$lib/qos/"
cp "$OUTPUT/libpthread.a" "$OUTPUT/picolibc/usr/lib/libm.a" "$OUTPUT/picolibc/usr/lib/libstdc++.a" \
	"$OUTPUT/picolibc/usr/lib/libstdc++_eh.a" "$OUTPUT/picolibc/usr/lib/libgcc_eh.a" "$lib/"
cp -L "$OUTPUT/toolchain/lib/libgcc.a" "$ROOT/Src/user/user.ld" "$lib/"
# without debug information: gcc's is compressed (zlib), and this lld is
# built without zlib
"$STRIP" --strip-debug "$lib"/*.a "$lib"/qos/*.a
for library in "$OUTPUT"/lib*.so; do
	cp "$library" "$lib/"
	soname=$(readelf -d "$library" | sed -n 's/.*(SONAME).*\[\(.*\)\]$/\1/p')
	[ -n "$soname" ] && cp "$library" "$lib/imports/$soname"
done
# QOS's C library (tools/make_toolchain.sh's libc.so), its paths in the
# sysroot: lld looks for an absolute path in a script of the sysroot there
modules=""
for module in channels fs userenv threads netsockets randomness netdev netstack; do
	modules="$modules /usr/lib/lib$module.so"
done
cat > "$lib/libc.so" <<SCRIPT
/* QOS's C library for programs (ports/llvm/sysroot.sh) */
GROUP ( /usr/lib/qos/libqosrt.a /usr/lib/qos/libposix.a /usr/lib/qos/libssp_nonshared.a /usr/lib/qos/libc.a
	AS_NEEDED ($modules ) )
SCRIPT

# the driver's configuration: QOS's include directories ahead of the
# sysroot's (as tools/make_toolchain.sh's for the build machine's clang)
cat > "$DATA/bin/x86_64-pc-qos-clang.cfg" <<CONFIG
# QOS programs with clang on QOS (ports/llvm/sysroot.sh): C and C++
--sysroot=/data/qos
-fuse-ld=lld
-Wl,-rpath-link,/data/qos/usr/lib/imports
-masm=intel
-fno-builtin
-ffunction-sections
-fdata-sections
-isystem /data/qos/include/runtime
-isystem /data/qos/include/posix
-isystem /data/qos/include/picolibc
-isystem /data/qos/include/gnu
-isystem /data/qos/include/libstdc++
-isystem /data/qos/include/cpp
-isystem /data/qos/include/fmt
CONFIG
cat > "$DATA/bin/x86_64-pc-qos-clang++.cfg" <<CONFIG
# QOS programs with clang++ on QOS (ports/llvm/sysroot.sh): gcc's libstdc++
# headers (after QOS's own, which adjust them), C++'s flags; no C++ library
# unless named (-lstdc++), as with QOS's other compilers
@x86_64-pc-qos-clang.cfg
-nostdinc++
-nostdlib++
-isystem /data/qos/c++/$GCC_VERSION
-isystem /data/qos/c++/$GCC_VERSION/x86_64-linux-gnu
-isystem /data/qos/c++/$GCC_VERSION/backward
-fno-exceptions
-fno-rtti
-fno-threadsafe-statics
-std=c++26
CONFIG
du -sh "$DATA"
