#!/bin/sh
# Build Output/qos.img (and Output/floppy.img, padded to 1.44MB for QEMU).
#
# Stage 2 (C++ in Src/cpp/ plus the entry code in Src/Root/corestg2.asm)
# is compiled to ELF objects, linked with Src/Root/corestg2.ld and turned
# into a flat binary. Also written: Output/corestg2.elf, Output/corestg2.map
# (link map) and Output/corestg2.lst (disassembly).
#
# Override tools with NASM=..., CXX=..., LD=..., OBJCOPY=..., OBJDUMP=...
set -e

cd "$(dirname "$0")"
ROOT=$(pwd)

NASM=${NASM:-/opt/compiler-explorer/nasm-2.16.01/bin/nasm}
LD=${LD:-ld}
OBJCOPY=${OBJCOPY:-objcopy}
OBJDUMP=${OBJDUMP:-objdump}
INC="-iSrc/include/"
. tools/cxxflags.sh

mkdir -p Output/obj

echo Standard prefixed parts
$NASM $INC Src/boot.asm -o Output/boot.prt
$NASM $INC Src/vdir.asm -o Output/vdir.prt

echo Directories
$NASM $INC Src/bindir.asm -o Output/bindir.prt
$NASM $INC Src/moddir.asm -o Output/moddir.prt

echo Core
$NASM $INC Src/Root/corefile.asm -o Output/corefile.prt

echo Stage 2
objs=Output/corestg2.o
$NASM -f elf32 $INC Src/Root/corestg2.asm -o Output/corestg2.o
for src in Src/cpp/*.cpp; do
	obj="Output/obj/$(basename "${src%.cpp}").o"
	# shellcheck disable=SC2086
	$CXX -c $QOS_FLAGS $CXXFLAGS "$src" -o "$obj"
	objs="$objs $obj"	# only what was built now, not stale objects
done
# shellcheck disable=SC2086
$LD -m elf_i386 -T Src/Root/corestg2.ld -Map Output/corestg2.map \
	-o Output/corestg2.elf $objs
$OBJCOPY -O binary Output/corestg2.elf Output/corestg2.prt
$OBJDUMP -d -M intel -C Output/corestg2.elf > Output/corestg2.lst

# Stage 2 is the file QCore2. It starts at sector QCORE2_SECTOR, right
# after QCore (stage 1, sectors 6-7), and is padded to whole sectors.
# Stage 1 reads it with one BIOS call on cylinder 0, head 0, so it has to
# end by sector 18; and it is loaded at 0x0A00 and must end before its
# .rodata/.data are copied to 0x2000 (Src/Root/corestg2.ld). Both allow
# 11 sectors.
QCORE2_SECTOR=8
QCORE2_MAX_SECTORS=11
size=$(wc -c < Output/corestg2.prt)
sectors=$(( (size + 511) / 512 ))
echo "  stage 2: $size bytes, $sectors of $QCORE2_MAX_SECTORS sectors"
if [ "$sectors" -gt "$QCORE2_MAX_SECTORS" ]; then
	echo "error: stage 2 is $sectors sectors, more than $QCORE2_MAX_SECTORS" >&2
	exit 1
fi
truncate -s $((sectors * 512)) Output/corestg2.prt

echo Root directory
$NASM $INC -DQCORE2_SECTOR=$QCORE2_SECTOR -DQCORE2_SECTORS=$sectors -DQCORE2_SIZE=$size \
	Src/root.asm -o Output/root.prt


echo Combine parts
cd Output
cat boot.prt vdir.prt root.prt bindir.prt moddir.prt corefile.prt corestg2.prt > qos.img
cp qos.img floppy.img
truncate -s 1474560 floppy.img
cd ..
