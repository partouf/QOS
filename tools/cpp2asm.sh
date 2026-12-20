#!/bin/sh
# Regenerate assembly from C++ sources, for reading. The image itself is
# built from objects by compile.sh; this shows the same code as NASM-style
# source (flags from tools/cxxflags.sh).
#
# usage: tools/cpp2asm.sh [file.cpp ...]
#   default: every .cpp under Src/cpp
#   output:  Output/asm/<path>.raw.s  g++ output as-is (<path>: under Src/cpp,
#                                     else the file's name)
#            Output/asm/<path>.s      after tools/asmfilter.sh
#   (the filtered file is NASM syntax)
#
# Override the compiler with CXX=..., add flags with CXXFLAGS=...
set -e

ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT="$ROOT/Output/asm"

. "$ROOT/tools/cxxflags.sh"

if [ $# -eq 0 ]; then
	# shellcheck disable=SC2046
	set -- $(find "$ROOT/Src/cpp" -name '*.cpp' | LC_ALL=C sort)
fi

mkdir -p "$OUT"
for src in "$@"; do
	case $src in
	"$ROOT"/Src/cpp/*) relative=${src#"$ROOT"/Src/cpp/} ;;
	Src/cpp/*) relative=${src#Src/cpp/} ;;
	*) relative=$(basename "$src") ;;
	esac
	name="$OUT/${relative%.*}"
	mkdir -p "$(dirname "$name")"
	echo "$src -> $name.s"
	# shellcheck disable=SC2086
	$CXX -S $QOS_FLAGS $CXXFLAGS "$src" -o "$name.raw.s"
	"$ROOT/tools/asmfilter.sh" "$name.raw.s" > "$name.s"
done
