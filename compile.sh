#!/bin/sh
# Build Output/qos.img (and Output/floppy.img, padded to 1.44MB for QEMU).
#
# Stage 2 (Src/Root/corestg2.asm + Src/cpp/common + Src/cpp/stage2) and
# QKernel (Src/Root/qkernel.asm + Src/cpp/common + Src/cpp/kernel) are
# compiled to ELF objects, linked with their .ld scripts and turned into
# flat binaries. Also written per program: Output/<name>.elf, .map (link
# map) and .lst (disassembly).
#
# The image is put together in two steps: the fixed start (boot sector,
# VDIR and root tables, QCore, QCore2, QKernel) by concatenating parts,
# then every directory and the other files with tools/qosfs ($QOSFS, not
# built by this script), which allocates their sectors.
#
# Override tools with NASM=..., CXX=..., LD=..., OBJCOPY=..., OBJDUMP=..., STRIP=..., NM=..., CXXFILT=...,
# QOSFS=... (the qosfs program, default Output/qosfs/qosfs)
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

# tools/qosfs writes the directories and files into the image. It isn't
# built here: build it with its own CMake files (see tools/qosfs/CMakeLists.txt)
# or point QOSFS at a built one.
QOSFS=${QOSFS:-Output/qosfs/qosfs}
if [ ! -x "$QOSFS" ]; then
	echo "error: qosfs not found at $QOSFS: build it with" >&2
	echo "  cmake -S tools/qosfs -B Output/qosfs -G Ninja && cmake --build Output/qosfs" >&2
	echo "or set QOSFS=path/to/qosfs" >&2
	exit 1
fi

# Output/compile_commands.json: every C++ compile of this run, for editors
# (VS Code's C/C++ extension, clangd). Each .cpp keeps the flags of the
# part it was first compiled for (common files: stage 2's). Written at the
# end, from the entries record_compile collects.
COMPILE_DB=Output/obj/compile_commands.part
: > "$COMPILE_DB"
# record_compile SOURCE OBJECT COMPILER-ARGUMENT...
record_compile() {
	src=$1; obj=$2; shift 2
	grep -qF "\"file\": \"$ROOT/$src\"" "$COMPILE_DB" && return 0
	# shellcheck disable=SC2116,SC2086
	printf '  {"directory": "%s", "file": "%s", "output": "%s", "command": "%s"},\n' \
		"$ROOT" "$ROOT/$src" "$ROOT/$obj" "$(echo $CXX "$@" -c "$src" -o "$obj")" >> "$COMPILE_DB"
}

# The headers in Src/cpp/include/qos/ are divided by who may use them:
#   qos/          the basics (qos.h, memory.h, string.h, io.h, cpuid.h, vga.h, uart.h, idt.h)
#   qos/abi/      contracts between two sides (boot_info, arguments, syscall, module_api)
#   qos/storage/  disks and file systems (stage 2 and modules)
#   qos/boot/     stage 2 only
#   qos/kernel/   QKernel only
#   qos/user/     user programs only
#   qos/modules/  the modules' interfaces, plain C++ (modules and programs)
# check_includes DIRS -- FORBIDDEN...: fail if a file under DIRS includes a
# header from one of the FORBIDDEN directories
check_includes() {
	dirs=""
	while [ "$1" != "--" ]; do dirs="$dirs $1"; shift; done
	shift
	for forbidden in "$@"; do
		# shellcheck disable=SC2086
		found=$(grep -rnE "#include \"qos/$forbidden" $dirs 2>/dev/null || true)
		if [ -n "$found" ]; then
			echo "error: layering: these may not include qos/$forbidden:" >&2
			echo "$found" >&2
			exit 1
		fi
	done
}
QOS_INCLUDE=Src/cpp/include/qos
check_includes Src/user -- kernel/ boot/ storage/
check_includes Src/cpp/kernel -- user/ boot/
check_includes Src/cpp/stage2 -- kernel/ user/
check_includes Src/cpp/common Src/modules -- kernel/ user/ boot/
check_includes $QOS_INCLUDE/*.h $QOS_INCLUDE/abi $QOS_INCLUDE/storage -- kernel/ user/ boot/
check_includes $QOS_INCLUDE/kernel -- user/ boot/
check_includes $QOS_INCLUDE/user -- kernel/ boot/ storage/
check_includes $QOS_INCLUDE/modules -- ""

echo Standard prefixed parts
$NASM $INC Src/boot.asm -o Output/boot.prt
$NASM $INC Src/vdir.asm -o Output/vdir.prt	# empty: qosfs adds the directories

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
			# shellcheck disable=SC2086
			record_compile "$src" "$obj" ${COMPILE_FLAGS:-$QOS_FLAGS} $COMPILE_EXTRA $CXXFLAGS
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

# import_library NAME OBJECT...
# Writes the import library Output/libNAME.so (soname NAME) of the exports
# in the objects (a module's, or QKernel's: the module events), which
# programs and modules link against: a stub shared library that only defines
# the exported symbols (each one a ud2), so ld turns a program's calls to
# them into PLT calls with R_386_JUMP_SLOT relocations that QKernel
# resolves when it loads the program. The exports are found in the
# module's objects: export_function<f> instantiates
# qos::module_api::detail::Function<&f, R (*)(parameters)>::invoke, which
# demangles to f's name and parameters ("testmod::add(unsigned int,
# unsigned int)"); the module's defined function that demangles to
# exactly that gives the mangled name. (The mangled invoke symbol does
# contain f's mangled name, but with substitutions that belong to the
# surrounding name, so it can't simply be cut out.) Only functions in the
# namespace NAME count, so one set of objects (QKernel's) can hold several
# modules.
import_library() {
	name=$1; shift
	objs="$*"
	mkdir -p "Output/obj/$name"
	# shellcheck disable=SC2086
	wanted=$($NM --defined-only $objs | awk '{print $3}' | grep '^_ZN3qos10module_api6detail8FunctionI' |
		$CXXFILT | sed -n 's/^qos::module_api::detail::Function<&\([^,]*\), [^(]*(\*)(\(.*\))>::invoke(.*$/\1(\2)/p' |
		grep "^$name::" | sort -u)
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
# Also writes the module's import library (import_library above).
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
		# shellcheck disable=SC2086
		record_compile "$src" "$obj" $QOS_FLAGS -fPIE $CXXFLAGS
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
	import_library "$name" $objs
}

# sectors NAME: size of Output/NAME.prt in whole sectors, padding it to that
sectors() {
	size=$(wc -c < "Output/$1.prt")
	count=$(( (size + 511) / 512 ))
	truncate -s $((count * 512)) "Output/$1.prt"
}

echo Stage 2
link_program corestg2 Src/Root/corestg2.asm Src/Root/corestg2.ld Src/cpp/common Src/cpp/stage2

# Stage 1 is the file QCore, sectors QCORE_SECTOR and the next (1024
# bytes), right after the root table. Stage 2 is the file QCore2. It
# starts at sector QCORE2_SECTOR, right after QCore, and is padded to
# whole sectors. Stage 1 reads it with one BIOS call on cylinder 0, head
# 0, so it has to end by sector 18 (that would allow 13); and it is
# loaded at 0x0A00 and must end before its .rodata/.data are copied to
# 0x2000 (Src/Root/corestg2.ld): 11 sectors, the limit.
QCORE_SECTOR=4
QCORE2_SECTOR=$((QCORE_SECTOR + 2))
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
# QKernel's own exports (the modules events, debug, programs, modules and acpi): from the objects just linked
kernel_objs=$objs
# shellcheck disable=SC2086
import_library events $kernel_objs
# shellcheck disable=SC2086
import_library debug $kernel_objs
# shellcheck disable=SC2086
import_library programs $kernel_objs
# shellcheck disable=SC2086
import_library modules $kernel_objs
# shellcheck disable=SC2086
import_library acpi $kernel_objs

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
link_module serial Src/modules/serial
LINK_EXTRA="-z now --hash-style=sysv --as-needed Output/libevents.so" link_module ata Src/modules/ata
LINK_EXTRA="-z now --hash-style=sysv --as-needed Output/libata.so Output/libevents.so Output/libdebug.so" link_module fs Src/modules/fs Src/cpp/common/qos_fs.cpp
LINK_EXTRA="-z now --hash-style=sysv --as-needed Output/libfs.so Output/libevents.so Output/libdebug.so Output/libprograms.so" link_module channels Src/modules/channels
LINK_EXTRA="-z now --hash-style=sysv --as-needed Output/libprograms.so" link_module startup Src/modules/startup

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
	COMPILE_FLAGS="$QOS_PROGRAM_FLAGS" COMPILE_EXTRA="-I$ROOT/Src/user/include -I$ROOT/third_party/fmt/include" \
	LINK_EXTRA="--no-dynamic-linker -z now --hash-style=sysv --as-needed Output/libtestmod.so Output/libata.so Output/libfs.so Output/libchannels.so Output/libmodules.so Output/libserial.so Output/libacpi.so $LIBGCC" \
		link_program "$1" - Src/user/user.ld "$2" Src/user/runtime Src/cpp/common/memory.cpp Src/cpp/common/string.cpp
	$STRIP --strip-all "Output/$1.elf" -o "Output/$1.prt"
}

echo Programs
build_program hello Src/user/hello
build_program ls Src/user/ls
build_program motd Src/user/motd
build_program evtest Src/user/evtest
build_program fstest Src/user/fstest
build_program echo Src/user/echo
build_program lsmod Src/user/lsmod
build_program cat Src/user/cat
build_program lsacpi Src/user/lsacpi

# Data files are stored as they are
cp Src/motd.txt Output/motd.txt.prt
cp Src/fstest.dat Output/fstest.dat.prt	# bin/fstest writes into it

echo Root directory
$NASM $INC \
	-DQCORE_SECTOR=$QCORE_SECTOR \
	-DQCORE2_SECTOR=$QCORE2_SECTOR -DQCORE2_SECTORS=$QCORE2_SECTORS -DQCORE2_SIZE=$QCORE2_SIZE \
	-DQKERNEL_SECTOR=$QKERNEL_SECTOR -DQKERNEL_SECTORS=$QKERNEL_SECTORS -DQKERNEL_SIZE=$QKERNEL_SIZE \
	Src/root.asm -o Output/root.prt

# The compile database (see record_compile): the entries without the last comma
{ echo "["; sed '$ s/,$//' "$COMPILE_DB"; echo "]"; } > Output/compile_commands.json

echo Combine parts
# The fixed start: everything the boot sector and stage 1 read by sector
cat Output/boot.prt Output/vdir.prt Output/root.prt Output/corefile.prt Output/corestg2.prt Output/qkernel.prt \
	> Output/qos.img
if [ $(( $(wc -c < Output/qos.img) / 512 )) != $((QKERNEL_SECTOR + QKERNEL_SECTORS - 1)) ]; then
	echo "error: the fixed start of the image doesn't end where QKernel does" >&2
	exit 1
fi

# The rest through qosfs, in this order: first the directories (bin and
# mods get their tables right after QKernel), then the files, each in the
# next free sectors (--grow: qos.img is exactly as long as it needs to be).
# qosfs checks names (12 characters, directories 14), 25 entries per
# table and 65535 bytes per file.
echo Files
DIRECTORIES="bin mods etc"
# (its output indented; sh has no pipefail, so the status is kept by hand)
qosfs() {
	qosfs_output=$("$QOSFS" Output/qos.img "$@" 2>&1) || {
		echo "$qosfs_output" >&2
		echo "error: qosfs $*" >&2
		exit 1
	}
	echo "$qosfs_output" | sed 's/^/  /'
}
# put PATH PART [-x]: Output/PART.prt as file PATH (-x: executable)
put() {
	qosfs put $3 "Output/$2.prt" "$1" --grow
}
# shellcheck disable=SC2086
qosfs mkdir $DIRECTORIES --grow
put bin/Hello		hello		-x
put bin/ls		ls		-x
put bin/motd		motd		-x
put bin/evtest		evtest		-x
put bin/fstest		fstest		-x
put bin/echo		echo		-x
put bin/lsmod		lsmod		-x
put bin/cat		cat		-x
put bin/lsacpi		lsacpi		-x
put mods/testmod	testmod
put mods/fs		fs
put mods/ata		ata
put mods/channels	channels
put mods/serial		serial
put mods/startup	startup
put etc/motd.txt	motd.txt
put etc/fstest.dat	fstest.dat
qosfs check

if [ "$(wc -c < Output/qos.img)" -gt 1474560 ]; then
	echo "error: Output/qos.img is larger than a 1.44MB floppy" >&2
	exit 1
fi
cp Output/qos.img Output/floppy.img
truncate -s 1474560 Output/floppy.img
