#!/bin/sh
# Regenerate assembly from C++ sources, for reading. The image itself is
# built from objects by compile.sh; this shows the same code as NASM-style
# source (flags from tools/cxxflags.sh).
#
# usage: tools/cpp2asm.sh [file.cpp ...]
#   default: every Src/cpp/*/*.cpp
#   output:  Output/asm/<name>.raw.s  g++ output as-is
#            Output/asm/<name>.s      after tools/asmfilter.sh
#   (the filtered file is NASM syntax, as once %included by corestg2.asm)
#
# Override the compiler with CXX=..., add flags with CXXFLAGS=...
set -e

ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT="$ROOT/Output/asm"

. "$ROOT/tools/cxxflags.sh"

if [ $# -eq 0 ]; then
	set -- "$ROOT"/Src/cpp/*/*.cpp
fi

mkdir -p "$OUT"
for src in "$@"; do
	name="$OUT/$(basename "${src%.*}")"
	echo "$src -> $name.s"
	# shellcheck disable=SC2086
	$CXX -S $QOS_FLAGS $CXXFLAGS "$src" -o "$name.raw.s"
	"$ROOT/tools/asmfilter.sh" "$name.raw.s" > "$name.s"
done
