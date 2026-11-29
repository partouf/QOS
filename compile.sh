#!/bin/sh
# Build Output/qos.img (and Output/floppy.img, padded to 1.44MB for QEMU).
#
# Override the assembler with NASM=..., the C++ compiler with CXX=...
set -e

cd "$(dirname "$0")"

NASM=${NASM:-/opt/compiler-explorer/nasm-2.16.01/bin/nasm}
INC="-iSrc/include/"

mkdir -p Output

echo C++
tools/cpp2asm.sh

echo Standard prefixed parts
$NASM $INC Src/boot.asm -o Output/boot.prt
$NASM $INC Src/vdir.asm -o Output/vdir.prt
$NASM $INC Src/root.asm -o Output/root.prt

echo Directories
$NASM $INC Src/bindir.asm -o Output/bindir.prt
$NASM $INC Src/moddir.asm -o Output/moddir.prt

echo Core
$NASM $INC Src/Root/corefile.asm -o Output/corefile.prt
$NASM $INC -iOutput/asm/ Src/Root/corestg2.asm -o Output/corestg2.prt

# stage 2 has a fixed size on disk (SSP1/LEN1 in root.asm): check and pad
STAGE2_SIZE=2048
size=$(wc -c < Output/corestg2.prt)
echo "  stage 2: $size of $STAGE2_SIZE bytes"
if [ "$size" -gt "$STAGE2_SIZE" ]; then
	echo "error: stage 2 is $size bytes, more than $STAGE2_SIZE" >&2
	exit 1
fi
truncate -s $STAGE2_SIZE Output/corestg2.prt


echo Combine parts
cd Output
cat boot.prt vdir.prt root.prt bindir.prt moddir.prt corefile.prt corestg2.prt > qos.img
cp qos.img floppy.img
truncate -s 1474560 floppy.img
cd ..
