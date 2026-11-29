#!/bin/sh
# Regenerate assembly from C++ sources.
#
# usage: tools/cpp2asm.sh [file.cpp ...]
#   default: every Src/cpp/*.cpp
#   output:  Output/asm/<name>.raw.s  g++ output as-is
#            Output/asm/<name>.s      after tools/asmfilter.sh
#   (GAS syntax, Intel mnemonics; not yet NASM-compatible)
#
# Override the compiler with CXX=..., add flags with CXXFLAGS=...
set -e

ROOT=$(cd "$(dirname "$0")/.." && pwd)
CXX=${CXX:-/opt/compiler-explorer/gcc-14.2.0/bin/g++}
OUT="$ROOT/Output/asm"

WARNINGS="-Wall -Wextra -Wno-unused-parameter -Wno-unused-variable"
FLAGS="-S -m32 -march=i386 -O3 -mpreferred-stack-boundary=2 -masm=intel
       -ffreestanding -nostdlib -fno-builtin
       -fno-exceptions -fno-rtti -fno-asynchronous-unwind-tables
       -fno-pic -fno-stack-protector -fno-threadsafe-statics
       -fcf-protection=none -fno-ident -std=c++26 $WARNINGS
       -fvisibility=hidden
       --param=min-pagesize=0"	# low addresses (BIOS data, IVT) are valid, not null+offset

if [ $# -eq 0 ]; then
	set -- "$ROOT"/Src/cpp/*.cpp
fi

mkdir -p "$OUT"
for src in "$@"; do
	name="$OUT/$(basename "${src%.*}")"
	echo "$src -> $name.s"
	# shellcheck disable=SC2086
	$CXX $FLAGS -I"$ROOT/Src/cpp/include" $CXXFLAGS "$src" -o "$name.raw.s"
	"$ROOT/tools/asmfilter.sh" "$name.raw.s" > "$name.s"
done
