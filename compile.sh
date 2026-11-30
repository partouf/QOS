#!/bin/sh
# Build Output/qos.img (and Output/floppy.img, padded to 1.44MB for QEMU).
#
# Stage 2 (Src/Root/corestg2.asm + Src/cpp/common + Src/cpp/stage2) and
# QKernel (Src/Root/qkernel.asm + Src/cpp/common + Src/cpp/kernel) are
# compiled to ELF objects, linked with their .ld scripts and turned into
# flat binaries. Also written per program: Output/<name>.elf, .map (link
# map) and .lst (disassembly).
#
# Override tools with NASM=..., CXX=..., LD=..., OBJCOPY=..., OBJDUMP=..., STRIP=..., NM=..., CXXFILT=...
set -e

cd "$(dirname "$0")"
ROOT=$(pwd)

NASM=${NASM:-/opt/compiler-explorer/nasm-2.16.01/bin/nasm}
LD=${LD:-ld}
OBJCOPY=${OBJCOPY:-objcopy}
OBJDUMP=${OBJDUMP:-objdump}
STRIP=${STRIP:-strip}
NM=${NM:-nm}
CXXFILT=${CXXFILT:-c++filt}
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

# link_program NAME ENTRY.asm|- SCRIPT.ld SOURCE...
# Compiles every .cpp in the source dirs (or a SOURCE that is a .cpp file)
# to Output/obj/NAME/, assembles
# the entry code (none with -), links with the script and writes Output/NAME.elf,
# .map (link map), .lst (disassembly), .gc (sections --gc-sections
# removed because nothing uses them) and .prt (flat binary). Only the
# objects built now are linked, so stale objects are harmless. Extra ld
# arguments (libraries, options) can be passed in LINK_EXTRA, extra
# compiler arguments in COMPILE_EXTRA, other compiler flags than
# $QOS_FLAGS in COMPILE_FLAGS.
link_program() {
	name=$1; entry=$2; script=$3; shift 3
	mkdir -p "Output/obj/$name"
	objs=""
	if [ "$entry" != "-" ]; then
		objs="Output/obj/$name/entry.o"
		$NASM -f elf32 $INC "$entry" -o "Output/obj/$name/entry.o"
	fi
	for source in "$@"; do
		if [ -d "$source" ]; then sources="$source/*.cpp"; else sources="$source"; fi
		for src in $sources; do
			obj="Output/obj/$name/$(basename "${src%.cpp}").o"
			# shellcheck disable=SC2086
			$CXX -c ${COMPILE_FLAGS:-$QOS_FLAGS} $COMPILE_EXTRA $CXXFLAGS "$src" -o "$obj"
			objs="$objs $obj"
		done
	done
	# shellcheck disable=SC2086
	$LD -m elf_i386 -T "$script" -Map "Output/$name.map" \
		--gc-sections --print-gc-sections -o "Output/$name.elf" $objs $LINK_EXTRA 2> "Output/$name.gc" ||
		{ cat "Output/$name.gc" >&2; exit 1; }
	$OBJCOPY -O binary "Output/$name.elf" "Output/$name.prt"
	$OBJDUMP -d -M intel -C "Output/$name.elf" > "Output/$name.lst"
}

# link_module NAME SOURCE...
# A ring 0 module: every .cpp in the source dirs (or a SOURCE that is a
# .cpp file), plus its own copy of
# memcpy/memcmp/... (Src/cpp/common/memory.cpp: g++ and the standard
# headers call them, e.g. std::string_view's ==) and of std::terminate /
# __cxa_pure_virtual (cxxabi.cpp: e.g. string_view::substr's range check), compiled
# position-independent (-fPIE) and linked as a self-contained PIE (no libraries, entry
# qos_module), stripped to Output/NAME.prt. QKernel's loader
# (qos::module) relocates it. A module that uses another module's exports
# is linked against that module's import library (LINK_EXTRA, with -z now);
# the loader binds those imports straight to the exported functions.
#
# Also writes the module's import library Output/libNAME.so (soname NAME),
# which programs link against: a stub shared library that only defines
# the exported symbols (each one a ud2), so ld turns a program's calls to
# them into PLT calls with R_386_JUMP_SLOT relocations that QKernel
# resolves when it loads the program. The exports are found in the
# module's objects: export_function<f> instantiates
# qos::module_api::detail::Function<&f, R (*)(parameters)>::invoke, which
# demangles to f's name and parameters ("testmod::add(unsigned int,
# unsigned int)"); the module's defined function that demangles to
# exactly that gives the mangled name. (The mangled invoke symbol does
# contain f's mangled name, but with substitutions that belong to the
# surrounding name, so it can't simply be cut out.)
link_module() {
	name=$1; shift
	mkdir -p "Output/obj/$name"
	objs=""
	sources=""
	for source in "$@"; do
		if [ -d "$source" ]; then sources="$sources $source/*.cpp"; else sources="$sources $source"; fi
	done
	for src in $sources Src/cpp/common/memory.cpp Src/cpp/common/cxxabi.cpp; do
		obj="Output/obj/$name/$(basename "${src%.cpp}").o"
		# shellcheck disable=SC2086
		$CXX -c $QOS_FLAGS -fPIE $CXXFLAGS "$src" -o "$obj"
		objs="$objs $obj"
	done
	# shellcheck disable=SC2086
	$LD -m elf_i386 -pie --no-dynamic-linker -z separate-code -z noexecstack \
		-e qos_module -Map "Output/$name.map" \
		--gc-sections --print-gc-sections -o "Output/$name.elf" $objs $LINK_EXTRA 2> "Output/$name.gc" ||
		{ cat "Output/$name.gc" >&2; exit 1; }
	$OBJDUMP -d -M intel -C "Output/$name.elf" > "Output/$name.lst"
	$STRIP --strip-all "Output/$name.elf" -o "Output/$name.prt"

	# shellcheck disable=SC2086
	wanted=$($NM --defined-only $objs | awk '{print $3}' | grep '^_ZN3qos10module_api6detail8FunctionI' |
		$CXXFILT | sed -n 's/^qos::module_api::detail::Function<&\([^,]*\), [^(]*(\*)(\(.*\))>::invoke(.*$/\1(\2)/p' |
		sort -u)
	exports=""
	: > "Output/obj/$name/imports.asm"
	# shellcheck disable=SC2086
	for symbol in $($NM --defined-only $objs | awk '$2 == "T" {print $3}' | sort -u); do
		if echo "$wanted" | grep -qxF -- "$($CXXFILT "$symbol")"; then
			exports="$exports $symbol"
			printf 'global %s:function\n%s:\n\tud2\n' "$symbol" "$symbol" >> "Output/obj/$name/imports.asm"
		fi
	done
	if [ "$(echo "$wanted" | grep -c .)" != "$(echo $exports | wc -w)" ]; then
		echo "error: $name exports functions it doesn't define:" >&2
		echo "$wanted" >&2
		exit 1
	fi
	$NASM -f elf32 "Output/obj/$name/imports.asm" -o "Output/obj/$name/imports.o"
	$LD -m elf_i386 -shared -soname "$name" -o "Output/lib$name.so" "Output/obj/$name/imports.o"
	echo "  $name exports: $exports"
}

# sectors NAME: size of Output/NAME.prt in whole sectors, padding it to that
sectors() {
	size=$(wc -c < "Output/$1.prt")
	count=$(( (size + 511) / 512 ))
	truncate -s $((count * 512)) "Output/$1.prt"
}

echo Stage 2
link_program corestg2 Src/Root/corestg2.asm Src/Root/corestg2.ld Src/cpp/common Src/cpp/stage2

# Stage 2 is the file QCore2. It starts at sector QCORE2_SECTOR, right
# after QCore (stage 1, sectors 6-7), and is padded to whole sectors.
# Stage 1 reads it with one BIOS call on cylinder 0, head 0, so it has to
# end by sector 18; and it is loaded at 0x0A00 and must end before its
# .rodata/.data are copied to 0x2000 (Src/Root/corestg2.ld). Both allow
# 11 sectors.
QCORE2_SECTOR=8
QCORE2_MAX_SECTORS=11
sectors corestg2
QCORE2_SIZE=$size; QCORE2_SECTORS=$count
echo "  stage 2: $QCORE2_SIZE bytes, $QCORE2_SECTORS of $QCORE2_MAX_SECTORS sectors"
if [ "$QCORE2_SECTORS" -gt "$QCORE2_MAX_SECTORS" ]; then
	echo "error: stage 2 is $QCORE2_SECTORS sectors, more than $QCORE2_MAX_SECTORS" >&2
	exit 1
fi

echo QKernel
link_program qkernel Src/Root/qkernel.asm Src/Root/qkernel.ld Src/cpp/common Src/cpp/kernel

# QKernel follows QCore2 on the disk. Stage 2 reads it through BiosDisk,
# across tracks and heads; the QOS format's 16-bit size field limits it
# to 65535 bytes.
QKERNEL_SECTOR=$((QCORE2_SECTOR + QCORE2_SECTORS))
sectors qkernel
QKERNEL_SIZE=$size; QKERNEL_SECTORS=$count
echo "  QKernel: $QKERNEL_SIZE bytes, $QKERNEL_SECTORS sectors from sector $QKERNEL_SECTOR"
if [ "$QKERNEL_SIZE" -gt 65535 ]; then
	echo "error: QKernel is $QKERNEL_SIZE bytes, the QOS format allows 65535" >&2
	exit 1
fi

# Modules are built first: programs link against their import libraries
echo Modules
link_module testmod Src/modules/testmod
link_module ata Src/modules/ata
LINK_EXTRA="-z now --hash-style=sysv --as-needed Output/libata.so" link_module fs Src/modules/fs Src/cpp/common/qos_fs.cpp

# Programs are compiled hosted (QOS_PROGRAM_FLAGS, see tools/cxxflags.sh),
# get the runtime (crt0, heap, the std::__throw_* functions) and their own
# copy of memcpy/memcmp/... and strlen (g++ and the standard headers call
# them), see Src/user/include ahead of
# the system headers (QOS's own
# <filesystem>, ...) and link against the import libraries of the modules: dynamic
# executables (PT_DYNAMIC), no interpreter, every import bound at load
# (-z now), DT_NEEDED only for the modules a program uses (--as-needed)
# build_program NAME DIR: the program in DIR (every .cpp in it), stored as
# a stripped ELF file Output/NAME.prt (QKernel's loader maps its segments)
# libgcc (static, freestanding: 64-bit division and the like, e.g. for
# std::to_chars of a 64-bit number), which -nostdlib leaves out
LIBGCC=$($CXX -m32 -print-libgcc-file-name)
build_program() {
	COMPILE_FLAGS="$QOS_PROGRAM_FLAGS" COMPILE_EXTRA="-I$ROOT/Src/user/include" \
	LINK_EXTRA="--no-dynamic-linker -z now --hash-style=sysv --as-needed Output/libtestmod.so Output/libata.so Output/libfs.so $LIBGCC" \
		link_program "$1" - Src/user/user.ld "$2" Src/user/runtime Src/cpp/common/memory.cpp Src/cpp/common/string.cpp
	$STRIP --strip-all "Output/$1.elf" -o "Output/$1.prt"
}

echo Programs
build_program hello Src/user/hello
build_program ls Src/user/ls
build_program motd Src/user/motd

# Data files are stored as they are
cp Src/motd.txt Output/motd.txt.prt

# Hello follows QKernel on the disk.
HELLO_SECTOR=$((QKERNEL_SECTOR + QKERNEL_SECTORS))
sectors hello
HELLO_SIZE=$size; HELLO_SECTORS=$count
echo "  Hello: $HELLO_SIZE bytes, $HELLO_SECTORS sectors from sector $HELLO_SECTOR"
if [ "$HELLO_SIZE" -gt 65535 ]; then
	echo "error: Hello is $HELLO_SIZE bytes, the QOS format allows 65535" >&2
	exit 1
fi

# testmod (built above) follows Hello on the disk
TESTMOD_SECTOR=$((HELLO_SECTOR + HELLO_SECTORS))
sectors testmod
TESTMOD_SIZE=$size; TESTMOD_SECTORS=$count
echo "  testmod: $TESTMOD_SIZE bytes, $TESTMOD_SECTORS sectors from sector $TESTMOD_SECTOR"
if [ "$TESTMOD_SIZE" -gt 65535 ]; then
	echo "error: testmod is $TESTMOD_SIZE bytes, the QOS format allows 65535" >&2
	exit 1
fi

# fs (built above) follows testmod (FSMOD_*: FS_* belongs to fs.inc)
FSMOD_SECTOR=$((TESTMOD_SECTOR + TESTMOD_SECTORS))
sectors fs
FSMOD_SIZE=$size; FSMOD_SECTORS=$count
echo "  fs: $FSMOD_SIZE bytes, $FSMOD_SECTORS sectors from sector $FSMOD_SECTOR"
if [ "$FSMOD_SIZE" -gt 65535 ]; then
	echo "error: fs is $FSMOD_SIZE bytes, the QOS format allows 65535" >&2
	exit 1
fi

# ata (built above) follows fs
ATAMOD_SECTOR=$((FSMOD_SECTOR + FSMOD_SECTORS))
sectors ata
ATAMOD_SIZE=$size; ATAMOD_SECTORS=$count
echo "  ata: $ATAMOD_SIZE bytes, $ATAMOD_SECTORS sectors from sector $ATAMOD_SECTOR"
if [ "$ATAMOD_SIZE" -gt 65535 ]; then
	echo "error: ata is $ATAMOD_SIZE bytes, the QOS format allows 65535" >&2
	exit 1
fi

# ls (built above) follows ata
LS_SECTOR=$((ATAMOD_SECTOR + ATAMOD_SECTORS))
sectors ls
LS_SIZE=$size; LS_SECTORS=$count
echo "  ls: $LS_SIZE bytes, $LS_SECTORS sectors from sector $LS_SECTOR"
if [ "$LS_SIZE" -gt 65535 ]; then
	echo "error: ls is $LS_SIZE bytes, the QOS format allows 65535" >&2
	exit 1
fi

# motd (built above) and the text file motd.txt follow ls
MOTD_SECTOR=$((LS_SECTOR + LS_SECTORS))
sectors motd
MOTD_SIZE=$size; MOTD_SECTORS=$count
echo "  motd: $MOTD_SIZE bytes, $MOTD_SECTORS sectors from sector $MOTD_SECTOR"
MOTDTXT_SECTOR=$((MOTD_SECTOR + MOTD_SECTORS))
sectors motd.txt
MOTDTXT_SIZE=$size; MOTDTXT_SECTORS=$count
echo "  motd.txt: $MOTDTXT_SIZE bytes, $MOTDTXT_SECTORS sectors from sector $MOTDTXT_SECTOR"
if [ "$MOTD_SIZE" -gt 65535 ] || [ "$MOTDTXT_SIZE" -gt 65535 ]; then
	echo "error: motd or motd.txt is larger than the QOS format allows (65535)" >&2
	exit 1
fi

echo Root directory
$NASM $INC \
	-DQCORE2_SECTOR=$QCORE2_SECTOR -DQCORE2_SECTORS=$QCORE2_SECTORS -DQCORE2_SIZE=$QCORE2_SIZE \
	-DQKERNEL_SECTOR=$QKERNEL_SECTOR -DQKERNEL_SECTORS=$QKERNEL_SECTORS -DQKERNEL_SIZE=$QKERNEL_SIZE \
	-DHELLO_SECTOR=$HELLO_SECTOR -DHELLO_SECTORS=$HELLO_SECTORS -DHELLO_SIZE=$HELLO_SIZE \
	-DTESTMOD_SECTOR=$TESTMOD_SECTOR -DTESTMOD_SECTORS=$TESTMOD_SECTORS -DTESTMOD_SIZE=$TESTMOD_SIZE \
	-DFSMOD_SECTOR=$FSMOD_SECTOR -DFSMOD_SECTORS=$FSMOD_SECTORS -DFSMOD_SIZE=$FSMOD_SIZE \
	-DATAMOD_SECTOR=$ATAMOD_SECTOR -DATAMOD_SECTORS=$ATAMOD_SECTORS -DATAMOD_SIZE=$ATAMOD_SIZE \
	-DLS_SECTOR=$LS_SECTOR -DLS_SECTORS=$LS_SECTORS -DLS_SIZE=$LS_SIZE \
	-DMOTD_SECTOR=$MOTD_SECTOR -DMOTD_SECTORS=$MOTD_SECTORS -DMOTD_SIZE=$MOTD_SIZE \
	-DMOTDTXT_SECTOR=$MOTDTXT_SECTOR -DMOTDTXT_SECTORS=$MOTDTXT_SECTORS -DMOTDTXT_SIZE=$MOTDTXT_SIZE \
	Src/root.asm -o Output/root.prt


echo Combine parts
cd Output
cat boot.prt vdir.prt root.prt bindir.prt moddir.prt corefile.prt corestg2.prt qkernel.prt hello.prt testmod.prt fs.prt ata.prt ls.prt motd.prt motd.txt.prt > qos.img
cp qos.img floppy.img
truncate -s 1474560 floppy.img
cd ..
