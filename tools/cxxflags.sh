# C++ compiler and flags for QOS, shared by compile.sh and tools/cpp2asm.sh.
# Source this file with ROOT set to the repository root. Sets:
#   CXX        compiler (override with CXX=...)
#   QOS_FLAGS  flags for both -c (objects) and -S (assembly)
#
# Extra flags can be added with CXXFLAGS=... by the callers.

CXX=${CXX:-/opt/compiler-explorer/gcc-14.2.0/bin/g++}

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

# Stage 2, QKernel and modules: freestanding (no C library behind them)
QOS_FLAGS="-ffreestanding $QOS_COMMON_FLAGS"

# User programs: hosted, so the hosted standard headers (<string>,
# <vector>, ...) are allowed. The C/C++ runtime they need is QOS's own
# (Src/user/runtime: crt0, heap, the std::__throw_* functions; memory.cpp,
# string.cpp); nothing comes from the C library whose headers the build
# machine provides (declarations only). -fhosted would be the C way back
# from -ffreestanding; for C++ g++ ignores it, so -ffreestanding is left out.
QOS_PROGRAM_FLAGS="$QOS_COMMON_FLAGS"
