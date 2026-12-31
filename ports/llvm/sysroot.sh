#!/bin/sh
# The package clang (Docs/Compiler.md): clang and ld.lld with what they need
# on QOS, staged in Output/ports/pkg/ports-stage/clang. The tree works in any
# directory: its configuration names files from its own place (<CFGDIR>).
#
#   bin/clang, ld.lld, ar,         the programs (llvm-ar, llvm-cxxfilt)
#   c++filt, llvm-objdump
#   bin/clang++, ranlib            small programs that start clang in its C++
#                                  mode, and ar s (launcher.cpp)
#   bin/x86_64-pc-qos-clang.cfg    the driver's default configuration
#   bin/x86_64-pc-qos-clang++.cfg  (found next to the program): the
#                                  sysroot, lld, QOS's include directories
#   lib/clang/N/include            clang's own headers (stddef.h, ...)
#   qos/                           the sysroot (--sysroot):
#     usr/include                  picolibc's headers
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
DATA=${1:-$ROOT/Output/ports/pkg/ports-stage/clang}
GCC=${GCC:-/opt/compiler-explorer/gcc-16.2.0}
GCC_VERSION=$("$GCC/bin/g++" -dumpversion)
CLANG_VERSION=$(ls "$BUILD/lib/clang")
STRIP=${STRIP:-strip}

mkdir -p "$DATA/bin" "$DATA/lib/clang/$CLANG_VERSION" "$DATA/qos/usr/lib/qos" "$DATA/qos/usr/lib/imports" \
	"$DATA/qos/include" "$DATA/qos/c++"

# the programs, without their symbols
"$STRIP" --strip-all -o "$DATA/bin/clang" "$BUILD/bin/clang"
"$STRIP" --strip-all -o "$DATA/bin/ar" "$BUILD/bin/llvm-ar"
"$STRIP" --strip-all -o "$DATA/bin/c++filt" "$BUILD/bin/llvm-cxxfilt"
"$STRIP" --strip-all -o "$DATA/bin/llvm-objdump" "$BUILD/bin/llvm-objdump"
# launcher NAME PROGRAM FIRST_ARGUMENT
launcher() {
	"$OUTPUT/toolchain/bin/x86_64-qos-g++" -O2 "-DNAME=\"$1\"" "-DPROGRAM=\"$2\"" "-DFIRST_ARGUMENT=\"$3\"" \
		"$ROOT/ports/llvm/launcher.cpp" -lstdc++ -o "$DATA/bin/$1"
	"$STRIP" --strip-all "$DATA/bin/$1"
}
launcher clang++ clang --driver-mode=g++
launcher ranlib ar s
"$STRIP" --strip-all -o "$DATA/bin/ld.lld" "$BUILD/bin/lld"
rm -rf "$DATA/lib/clang/$CLANG_VERSION/include"
cp -r "$BUILD/lib/clang/$CLANG_VERSION/include" "$DATA/lib/clang/$CLANG_VERSION/include"

# headers
rm -rf "$DATA/qos/usr/include" "$DATA/qos/include" "$DATA/qos/c++"
mkdir -p "$DATA/qos/include" "$DATA/qos/c++"
# picolibc's own: the ports' libraries aren't in the package
python3 -I - "$OUTPUT" "$DATA/qos/usr/include" <<'PYTHON'
import json, os, shutil, sys
output, target = sys.argv[1:]
source = output + "/picolibc/usr/include/"
for path in json.load(open(output + "/picolibc-build/meson-info/intro-installed.json")).values():
    if path.startswith(source):
        to = os.path.join(target, path[len(source):])
        os.makedirs(os.path.dirname(to), exist_ok=True)
        shutil.copyfile(path, to)
PYTHON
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
modules=$(grep -o 'lib[a-z0-9_]*\.so' "$OUTPUT/toolchain/lib/libc.so" | sed 's|^| /usr/lib/|' | tr -d '\n')
cat > "$lib/libc.so" <<SCRIPT
/* QOS's C library for programs (ports/llvm/sysroot.sh) */
GROUP ( /usr/lib/qos/libqosrt.a /usr/lib/qos/libposix.a /usr/lib/qos/libssp_nonshared.a /usr/lib/qos/libc.a
	AS_NEEDED ($modules ) )
SCRIPT

# the driver's configuration: QOS's include directories ahead of the
# sysroot's (as tools/make_toolchain.sh's for the build machine's clang)
cat > "$DATA/bin/x86_64-pc-qos-clang.cfg" <<CONFIG
# QOS programs with clang on QOS (ports/llvm/sysroot.sh): C and C++
--sysroot=<CFGDIR>/../qos
-fuse-ld=lld
-Wl,-rpath-link,<CFGDIR>/../qos/usr/lib/imports
-masm=intel
-fno-builtin
-ffunction-sections
-fdata-sections
-isystem <CFGDIR>/../qos/include/runtime
-isystem <CFGDIR>/../qos/include/posix
-isystem <CFGDIR>/../qos/include/picolibc
-isystem <CFGDIR>/../qos/include/gnu
-isystem <CFGDIR>/../qos/include/libstdc++
-isystem <CFGDIR>/../qos/include/cpp
-isystem <CFGDIR>/../qos/include/fmt
CONFIG
cat > "$DATA/bin/x86_64-pc-qos-clang++.cfg" <<CONFIG
# QOS programs with clang++ on QOS (ports/llvm/sysroot.sh): gcc's libstdc++
# headers (after QOS's own, which adjust them), C++'s flags; no C++ library
# unless named (-lstdc++), as with QOS's other compilers
@x86_64-pc-qos-clang.cfg
-nostdinc++
-nostdlib++
-isystem <CFGDIR>/../qos/c++/$GCC_VERSION
-isystem <CFGDIR>/../qos/c++/$GCC_VERSION/x86_64-linux-gnu
-isystem <CFGDIR>/../qos/c++/$GCC_VERSION/backward
-fno-exceptions
-fno-rtti
-fno-threadsafe-statics
-std=c++26
CONFIG
cat > "$DATA/pkginfo.json" <<'JSON'
{"summary": "clang, ld.lld and ar: a C and C++ compiler that makes QOS programs",
 "description": "LLVM's development version with the QOS target. clang hello.c -o hello; clang++ hello.cpp -lstdc++ -o hello. The headers and libraries of QOS programs are in the package; C++ is without exceptions and RTTI. Compile in a directory on a disk (its temporary files go there). Since 24.0.1 with c++filt, since 24.0.2 with llvm-objdump.",
 "category": "devel"}
JSON
du -sh "$DATA"
