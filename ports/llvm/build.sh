#!/bin/sh
# clang and ld.lld as 64-bit QOS programs (Docs/Compiler.md), cross-built
# with QOS's own compiler (x86_64-qos-g++, cmake/qos-toolchain.cmake) from
# LLVM with the QOS target (/opt/git/llvm-project, branch qos-target; LLVM=
# for another checkout, COMMIT= for another commit). Steps:
#
#   ports/llvm/build.sh source      the commit's llvm, clang, lld, cmake,
#                                   third-party, libc and libunwind's headers
#                                   (no tests, no docs)
#                                   into Output/ports/llvm-src, with the
#                                   patches here (qos-host.patch) applied
#   ports/llvm/build.sh configure   CMake in Output/ports/llvm-qos
#   ports/llvm/build.sh build       ninja clang lld llvm-ar llvm-cxxfilt
#                                   llvm-objdump there (long: run it in the background);
#                                   bin/clang, bin/lld, ...
#   ports/llvm/build.sh sysroot     the package clang, staged
#                                   (Output/ports/pkg/ports-stage/clang: bin/,
#                                   lib/clang/N/include, qos/: headers,
#                                   libraries, user.ld)
#
# The checkout is only read (git archive): the patches go to the copy.
#
# CMake's checks for functions only compile (QOS's toolchain file links
# nothing), so they find whatever a header declares: the ones QOS declares
# but doesn't have, or has without what LLVM uses with them, are given
# (getauxval: no AT_PAGESZ; futimes; the unwinder's; librt). libbacktrace
# (a port in the sysroot) is left out: LLVM is built without backtraces.
#
# LLVM itself (QOS as the host, not as the target):
#   qos-host.patch   the program's own path through /proc/self/exe (as on
#                    Linux; dladdr gives a path from the root without its
#                    '/', which realpath reads as relative), no <sysexits.h>
#                    (EX_IOERR's usual value, as on Windows), no ru_maxrss
#                    in picolibc's struct rusage, POSIX's f_flag in statvfs
#                    and every file system local, no wait4 (waitpid), and
#                    QOS's limits on a program's arguments (64, 3072 bytes:
#                    more goes into a response file, as cc1's ~70 do)
# libstdc++ with threads (include/bits/ here, ahead of QOS's): LLVM names
# std::mutex and friends even without threads; they are libstdc++'s POSIX
# ones on libpthread, and libstdcxx_support.cpp has what libstdc++.a would
# (QOS's is built without them and without an aligned operator new).
# qos_stand_ins.cpp: POSIX functions libposix lacks, as far as LLVM needs
# them (alarm, getsid, mprotect, posix_madvise). libgcc_eh: the unwinder
# libstdc++'s exception_ptr names (never called: no exceptions).
set -e
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
LLVM=${LLVM:-/opt/git/llvm-project}
COMMIT=${COMMIT:-a9489d447e33}
SOURCE=$ROOT/Output/ports/llvm-src
BUILD=$ROOT/Output/ports/llvm-qos
OUTPUT=$ROOT/Output/x86_64
# the build machine's LLVM of the same commit: tablegen
HOST_TOOLS=${HOST_TOOLS:-$LLVM/build-qos/bin}
JOBS=${JOBS:-$(nproc)}

source_tree() {
	mkdir -p "$SOURCE"
	git -C "$LLVM" archive --format=tar "$COMMIT" -- llvm clang lld cmake third-party libc libunwind/include \
		':(exclude)llvm/test' ':(exclude)clang/test' ':(exclude)lld/test' ':(exclude)llvm/unittests' \
		':(exclude)clang/unittests' ':(exclude)llvm/docs' ':(exclude)clang/docs' \
		':(exclude)third-party/benchmark' ':(exclude)libc/test' ':(exclude)libc/docs' \
		':(exclude)libc/benchmarks' | tar -x -C "$SOURCE"
	for patch in "$ROOT"/ports/llvm/*.patch; do
		patch -d "$SOURCE" -p1 -N < "$patch"
	done
}

configure() {
	mkdir -p "$BUILD"
	# compiled before CMake, which links nothing (QOS's toolchain file:
	# its checks only compile)
	for name in libstdcxx_support qos_stand_ins; do
		"$OUTPUT/toolchain/bin/x86_64-qos-g++" -fno-lto -O2 -std=c++17 -I"$ROOT/ports/llvm/include" \
			-c "$ROOT/ports/llvm/$name.cpp" -o "$BUILD/$name.o"
	done
	flags="-fno-lto -I$ROOT/ports/llvm/include"
	cmake -S "$SOURCE/llvm" -B "$BUILD" -G Ninja \
		-DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/qos-toolchain.cmake" -DQOS_ARCH=x86_64 -DQOS_OUTPUT="$OUTPUT" \
		-DUNIX=1 \
		-DCMAKE_BUILD_TYPE=Release \
		-DCMAKE_C_FLAGS="$flags" -DCMAKE_CXX_FLAGS="$flags" \
		-DCMAKE_C_FLAGS_RELEASE="-O2 -DNDEBUG" -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" \
		-DCMAKE_CXX_STANDARD_LIBRARIES="$BUILD/libstdcxx_support.o $BUILD/qos_stand_ins.o -lstdc++ -lpthread -lgcc_eh" \
		-DLLVM_ENABLE_PROJECTS="clang;lld" -DLLVM_TARGETS_TO_BUILD=X86 \
		-DLLVM_HOST_TRIPLE=x86_64-pc-qos -DLLVM_DEFAULT_TARGET_TRIPLE=x86_64-pc-qos \
		-DLLVM_NATIVE_TOOL_DIR="$HOST_TOOLS" -DLLVM_TABLEGEN="$HOST_TOOLS/llvm-tblgen" \
		-DCLANG_TABLEGEN="$HOST_TOOLS/clang-tblgen" \
		-DLLVM_ENABLE_THREADS=OFF -DLLVM_ENABLE_PIC=OFF -DBUILD_SHARED_LIBS=OFF \
		-DLLVM_BUILD_LLVM_DYLIB=OFF -DLLVM_LINK_LLVM_DYLIB=OFF -DLLVM_ENABLE_PLUGINS=OFF \
		-DCLANG_PLUGIN_SUPPORT=OFF \
		-DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_ZSTD=OFF -DLLVM_ENABLE_LIBXML2=OFF -DLLVM_ENABLE_LIBEDIT=OFF \
		-DLLVM_ENABLE_LIBPFM=OFF -DLLVM_ENABLE_FFI=OFF -DLLVM_ENABLE_CURL=OFF -DLLVM_ENABLE_HTTPLIB=OFF \
		-DLLVM_ENABLE_ONDISK_CAS=OFF -DLLVM_ENABLE_TELEMETRY=OFF \
		-DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF \
		-DLLVM_INCLUDE_DOCS=OFF -DLLVM_BUILD_TOOLS=OFF -DLLVM_INCLUDE_UTILS=OFF \
		-DCLANG_INCLUDE_TESTS=OFF -DCLANG_INCLUDE_DOCS=OFF -DCLANG_BUILD_TOOLS=OFF \
		-DCLANG_ENABLE_CIR=OFF -DCLANG_ENABLE_STATIC_ANALYZER=OFF -DCLANG_ENABLE_OBJC_REWRITER=OFF \
		-DLLVM_ENABLE_BACKTRACES=OFF -DLLVM_ENABLE_CRASH_OVERRIDES=OFF \
		-DLLVM_ENABLE_UNWIND_TABLES=OFF -DLLVM_ENABLE_EH=OFF -DLLVM_ENABLE_RTTI=OFF \
		-DHAVE_GETAUXVAL=0 -DHAVE_FUTIMES=0 -DHAVE__UNWIND_BACKTRACE=0 -DHAVE_REGISTER_FRAME=0 \
		-DHAVE_DEREGISTER_FRAME=0 -DHAVE_UNW_ADD_DYNAMIC_FDE=0 -DHAVE_LIBRT=0 \
		-DCMAKE_DISABLE_FIND_PACKAGE_Backtrace=ON -DLLVM_APPEND_VC_REV=OFF \
		"$@"
}

case $1 in
source) source_tree ;;
configure) shift; configure "$@" ;;
build) cd "$BUILD" && ninja -j"$JOBS" clang lld llvm-ar llvm-cxxfilt llvm-objdump ;;
sysroot) shift; "$ROOT/ports/llvm/sysroot.sh" "$@" ;;
*) sed -n '2,/^set -e/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 2 ;;
esac
