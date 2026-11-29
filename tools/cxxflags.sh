# C++ compiler and flags for QOS, shared by compile.sh and tools/cpp2asm.sh.
# Source this file with ROOT set to the repository root. Sets:
#   CXX        compiler (override with CXX=...)
#   QOS_FLAGS  flags for both -c (objects) and -S (assembly)
#
# Extra flags can be added with CXXFLAGS=... by the callers.

CXX=${CXX:-/opt/compiler-explorer/gcc-14.2.0/bin/g++}

QOS_WARNINGS="-Wall -Wextra -Wno-unused-parameter -Wno-unused-variable"

# -masm=intel                 inline asm in the headers is Intel syntax
# -Os                         stage 2 is a boot loader with a fixed size (11 sectors);
#                             at -O3 g++ unrolls loops and it no longer fits.
#                             Watch compile.sh's report.
# -mpreferred-stack-boundary=2  nothing keeps the stack 16-byte aligned
# -fvisibility=hidden         QOS_EXPORT marks what NASM code may use
# --param=min-pagesize=0      low addresses (BIOS data, IVT) are valid, not null+offset
QOS_FLAGS="-m32 -march=i386 -Os -mpreferred-stack-boundary=2 -masm=intel
       -ffreestanding -nostdlib -fno-builtin
       -fno-exceptions -fno-rtti -fno-asynchronous-unwind-tables
       -fno-pic -fno-stack-protector -fno-threadsafe-statics
       -fcf-protection=none -fno-ident -std=c++26 $QOS_WARNINGS
       -fvisibility=hidden
       --param=min-pagesize=0
       -I$ROOT/Src/cpp/include"
