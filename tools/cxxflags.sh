# C++ compiler and flags for QOS, shared by compile.sh and tools/cpp2asm.sh.
# Source this file with ROOT set to the repository root. Sets:
#   CXX        compiler (override with CXX=...)
#   QOS_FLAGS  flags for both -c (objects) and -S (assembly)
#
# Extra flags can be added with CXXFLAGS=... by the callers.

CXX=${CXX:-/opt/compiler-explorer/gcc-16.2.0/bin/g++}

QOS_WARNINGS="-Wall -Wextra -Wno-unused-parameter -Wno-unused-variable"

# -march=i686                 Pentium Pro (P6) or newer: g++ may use cmov etc., and the
#                             kernel uses invlpg (486+). Older CPUs fault with #UD.
# -masm=intel                 inline asm in the headers is Intel syntax
# -Os                         stage 2 is a boot loader with a fixed size (11 sectors);
#                             at -O3 g++ unrolls loops and it no longer fits.
#                             Watch compile.sh's report.
# -mpreferred-stack-boundary=2  nothing keeps the stack 16-byte aligned
# -fvisibility=hidden         QOS_EXPORT marks what NASM code may use
# --param=min-pagesize=0      low addresses (BIOS data, IVT) are valid, not null+offset
# -ffunction-sections -fdata-sections  one section per function / variable, so that
#                             ld --gc-sections (compile.sh) can drop unused ones
QOS_COMMON_FLAGS="-m32 -march=i686 -Os -mpreferred-stack-boundary=2 -masm=intel
       -nostdlib -fno-builtin
       -fno-exceptions -fno-rtti -fno-asynchronous-unwind-tables
       -fno-pic -fno-stack-protector -fno-threadsafe-statics
       -fcf-protection=none -fno-ident -std=c++26 $QOS_WARNINGS
       -fvisibility=hidden
       --param=min-pagesize=0
       -ffunction-sections -fdata-sections
       -I$ROOT/Src/cpp/include"

# Stage 2, QKernel and modules: freestanding (no C library behind them).
# QKernel pages with PAE (and NX) unless QOS_PAE=0: classic paging
# (qos/kernel/paging.h)
QOS_PAE=${QOS_PAE:-1}
QOS_FLAGS="-ffreestanding $QOS_COMMON_FLAGS"
[ "$QOS_PAE" = 1 ] && QOS_FLAGS="$QOS_FLAGS -DQOS_PAE"
# QOS_RELEASE=1: a release image's QKernel, which refuses modules and
# programs of clearances 0-2 that aren't signed with a release key
# (qos/kernel/signatures.h, Docs/Signing.md); give it to every build of
# that image
[ "${QOS_RELEASE:-0}" = 1 ] && QOS_FLAGS="$QOS_FLAGS -DQOS_RELEASE"

# QKernel in the 64-bit image (QOS_64=1, Docs/LongMode.md): x86-64 with
# PAE always (long mode is PAE), no red zone (an interrupt in ring 0 pushes
# onto the same stack), no SSE registers (ring 0 has no floating point),
# and the ABI's 16-byte stack alignment. It runs in the top 2GB
# (Docs/KernelAddressSpace.md): -mcmodel=kernel, its addresses as
# sign-extended 32-bit numbers.
QOS_KERNEL64_FLAGS="$(echo "$QOS_FLAGS" | sed 's/-m32 -march=i686/-m64 -march=x86-64 -mcmodel=kernel -mno-red-zone -mgeneral-regs-only/; s/-mpreferred-stack-boundary=2//; s/-DQOS_PAE//') -DQOS_PAE -DQOS_64"

# Modules: hosted, so the C++ library's containers and strings compile
# (std::string, std::vector: <string> and <vector> refuse -ffreestanding).
# The C headers are picolibc's, as for programs (the sysroot; nothing of
# picolibc is linked), libstdc++'s target headers adjusted for it
# (Src/user/runtime/include, third_party/libstdc++; none of Src/user/compat:
# modules aren't linked with libposix); the runtime is the module
# runtime (Src/cpp/module: operator new on the kernel heap, QKernel's module
# memory), linked into every module by tools/build_lib.sh.
# Modules and programs are optimised across their files at the link
# (-flto); fat objects keep ordinary code next to GCC's intermediate code,
# so nm still reads them (tools/build_lib.sh's import_library) and a link
# without the plugin still works. Stage 2 and QKernel stay without.
QOS_LTO_FLAGS="-flto=auto -ffat-lto-objects"
QOS_MODULE_FLAGS="$QOS_COMMON_FLAGS $QOS_LTO_FLAGS --sysroot=$ROOT/Output/picolibc -I$ROOT/Src/user/runtime/include -I$ROOT/third_party/libstdc++"
# The modules of the 64-bit image: as QKernel's there (picolibc's headers
# take the width from the compiler, libstdc++'s c++config.h from gcc's own)
QOS_MODULE64_FLAGS="$(echo "$QOS_MODULE_FLAGS" | sed 's/-m32 -march=i686/-m64 -march=x86-64 -mno-red-zone -mgeneral-regs-only/; s/-mpreferred-stack-boundary=2//') -DQOS_64"

# User programs: hosted, so the hosted standard headers (<string>,
# <vector>, ...) are allowed. Their C library is picolibc
# (third_party/picolibc), installed by tools/build_lib.sh as the sysroot
# Output/picolibc: --sysroot puts its headers where the build machine's
# /usr/include would be (after gcc's C++ headers, as include_next wants
# them), so none of the build machine's C headers are seen. The rest of
# the runtime is QOS's own (Src/user/runtime: crt0, operator new, the
# std::__throw_* functions; Src/user/compat/posix: the POSIX calls picolibc
# needs). -fhosted would be the C way back from -ffreestanding; for C++
# g++ ignores it, so -ffreestanding is left out.
# Default visibility: a program exports what its shared libraries take
# from it (malloc, the POSIX calls: libposix and the runtime are compiled
# with these flags).
# The programs' flags are these, with -fvisibility=default, -fno-pic and
# the sysroot Output/picolibc, in QOS's compilers for programs
# (tools/make_toolchain.sh: i686-qos-g++, which the scripts and the CMake
# toolchain use); keep the two in sync.
