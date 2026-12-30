#!/bin/sh
# Build Output/qos.img: the full build. To rebuild only some modules, programs or QKernel and put
# them into the existing images, use build.sh (see CLAUDE.md, "Which
# build"). The build functions and the lists of parts are in
# tools/build_lib.sh.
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
#
# In steps: ./compile.sh STEP [NAME...] [STEP [NAME...]]..., in this order
# (each step only needs the ones before it to have run once):
#   boot       the header layering check, boot sector, stage 1, stage 2
#   kernel     QKernel, and the check of the image's fixed start
#   modules    the modules (NAME...: only these)
#   libraries  the libraries for programs (NAME...: only these)
#   runtime    picolibc, the toolchain and the programs' static libraries, rebuilt
#   programs   the programs (NAME...: only these, so they can go in batches)
#   data       the data files
#   image      Output/qos.img of the parts, compile_commands.json, the reference copy
# Without a step: all of them, in that order. Each step keeps its own
# part of the compile database (Output/obj/compile_commands.STEP.part).
set -e

cd "$(dirname "$0")"
. tools/build_lib.sh

ALL_STEPS="boot kernel modules libraries runtime programs data image"

# compile_db STEP [NAME...]: COMPILE_DB is the step's own part, emptied
# when the step builds all of its parts (in batches each adds its own;
# record_compile leaves out a file it holds)
compile_db() {
	COMPILE_DB=Output/obj/compile_commands.$1.part
	if [ $# -eq 1 ] || [ ! -f "$COMPILE_DB" ]; then : > "$COMPILE_DB"; fi
}

# padded_part NAME: Output/NAME.prt padded to whole sectors (sectors), with
# size its length before (Output/NAME.size, written when it was linked)
padded_part() {
	sectors "$1"
	size=$(cat "Output/$1.size")
}

# The image's fixed start, from the parts the boot and kernel steps built: sets
# QCORE_SECTOR, QCORE2_SECTOR/_SIZE/_SECTORS, QKERNEL_SECTOR/_SIZE/_SECTORS
fixed_start_layout() {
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
	padded_part corestg2
	QCORE2_SIZE=$size; QCORE2_SECTORS=$count
	# QKernel follows QCore2 on the disk. Stage 2 reads it through BiosDisk,
	# across tracks and heads, to 1MB; with its .bss it must end below the
	# boot files at 2MB (qkernel.ld checks that, this only the file).
	QKERNEL_SECTOR=$((QCORE2_SECTOR + QCORE2_SECTORS))
	padded_part qkernel
	QKERNEL_SIZE=$size; QKERNEL_SECTORS=$count
}

step_boot() {
compile_db boot
check_layering

echo Standard prefixed parts
$NASM $INC Src/boot.asm -o Output/boot.prt
$NASM $INC Src/vdir.asm -o Output/vdir.prt	# empty: qosfs adds the directories

echo Core
$NASM $INC Src/Root/corefile.asm -o Output/corefile.prt

echo Stage 2
link_program corestg2 Src/Root/corestg2.asm Src/Root/corestg2.ld Src/cpp/common Src/cpp/stage2
wc -c < Output/corestg2.prt > Output/corestg2.size
}

step_kernel() {
compile_db kernel
echo QKernel
build_kernel
wc -c < Output/qkernel.prt > Output/qkernel.size

fixed_start_layout
echo "  stage 2: $QCORE2_SIZE bytes, $QCORE2_SECTORS of $QCORE2_MAX_SECTORS sectors"
if [ "$QCORE2_SECTORS" -gt "$QCORE2_MAX_SECTORS" ]; then
	echo "error: stage 2 is $QCORE2_SECTORS sectors, more than $QCORE2_MAX_SECTORS" >&2
	exit 1
fi
echo "  QKernel: $QKERNEL_SIZE bytes, $QKERNEL_SECTORS sectors from sector $QKERNEL_SECTOR"
if [ "$QKERNEL_SIZE" -gt 1048576 ]; then
	echo "error: QKernel is $QKERNEL_SIZE bytes, it must fit below the boot files (1MB)" >&2
	exit 1
fi
}

# Modules are built before programs: programs link against their import libraries
step_modules() {
compile_db modules $*
echo Modules
for module in ${*:-$MODULES $TEST_MODULES}; do
	build_module "$module"
done
}

step_libraries() {
compile_db libraries $*
echo Libraries for programs
for library in ${*:-$LIBRARIES}; do
	build_library "$library"
done
}

# Output/libposix.a and the others once, rebuilt, so their files are in
# the compile database
step_runtime() {
compile_db runtime
echo Runtime for programs
POSIX_LIBRARY_REBUILD=1
build_program_libraries
}

step_programs() {
COMPILE_DB=Output/obj/compile_commands.runtime.part	# build_program only rebuilds what changed
echo Programs
programs=${*:-$PROGRAMS $DATA_PROGRAMS $TEST_PROGRAMS}	# the last two only for tools/make_test_disk.sh
# all of them in one build, side by side; build_program then only copies them out
build_program_libraries
configure_programs
# shellcheck disable=SC2086
$CMAKE --build $OUT/cmake --target $programs -- --quiet || exit 1
for program in $programs; do
	build_program "$program"
done
}

step_data() {
echo Data files
build_data
}

step_image() {
compile_db image
fixed_start_layout
cmake_compile_commands

echo Root directory
$NASM $INC \
	-DQCORE_SECTOR=$QCORE_SECTOR \
	-DQCORE2_SECTOR=$QCORE2_SECTOR -DQCORE2_SECTORS=$QCORE2_SECTORS -DQCORE2_SIZE=$QCORE2_SIZE \
	-DQKERNEL_SECTOR=$QKERNEL_SECTOR -DQKERNEL_SECTORS=$QKERNEL_SECTORS -DQKERNEL_SIZE=$QKERNEL_SIZE \
	Src/root.asm -o Output/root.prt

# The compile database (see record_compile): the steps' parts, the entries
# without the last comma
{ echo "["; cat $(for step in $ALL_STEPS; do echo "Output/obj/compile_commands.$step.part"; done | while read -r part; do [ -f "$part" ] && echo "$part"; done) | sed '$ s/,$//'; echo "]"; } > Output/compile_commands.json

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
# table and 65535 sectors on the disk.
echo Files
DIRECTORIES="bin sbin mods etc lib"
qosfs_run Output/qos.img mkdir $DIRECTORIES --grow
for program in $PROGRAMS; do
	image_put Output/qos.img "$(program_file "$program")" "$program" -x -c 4 --grow
done
for module in $MODULES; do
	image_put Output/qos.img "mods/$module" "$module" -m -c 1 --grow
	put_module_files Output/qos.img "$module"
done
for data_file in $DATA_FILES; do
	image_put Output/qos.img "etc/$data_file" "$data_file" -c "$(data_file_clearance "$data_file")" --grow
done
image_put Output/qos.img etc/trusted_keys trusted_keys -c 0 --grow	# clearance 0: Docs/Signing.md
qosfs_run Output/qos.img check

# QOS's own libraries for programs and the shared libraries the ports
# installed (./ports.sh) into lib/
set --
for library in $LIBRARIES; do
	set -- "$@" "Output/libraries/lib$library.so"
done
for library in Output/picolibc/usr/lib/*.so; do
	[ -f "$library" ] && set -- "$@" "$library"
done
if [ $# -gt 0 ]; then
	echo "Libraries"
	put_libraries "$@"
fi

# The programs of the ports built with --programs (Output/NAME.prt, kept
# by ./ports.sh --programs) into bin/; test/ and data/ ones only on the
# test disk (tools/make_test_disk.sh), never on the QOS volume
for recipe in ports/*.sh; do
	for pair in $(sed -n 's/^PORT_PROGRAMS="\(.*\)"/\1/p' "$recipe"); do
		path=${pair#*:}
		case $path in test/* | data/*) continue ;; */*) ;; *) path="bin/$path" ;; esac
		name=${path##*/}
		if [ -f "Output/$name.prt" ]; then
			echo "  $path:"
			image_put Output/qos.img "$path" "$name" -x -c 4 --grow
		fi
	done
done
keep_room

# The reference copy of a full build: tests that change the images (disk
# writes) or break them start again from it (cp Output/reference/*.img
# Output/, then ./build.sh for what changed since). A build with temporary
# test code in it doesn't replace it: TEST_BUILD=1 ./compile.sh
if [ -z "$TEST_BUILD" ]; then
	mkdir -p Output/reference
	cp Output/qos.img Output/reference/
	echo "reference: Output/reference/qos.img"
fi
}

# The steps and their names, in order: a word that is a step starts one,
# the words after it are its names
[ $# -eq 0 ] && set -- $ALL_STEPS
step=""; names=""
run_step() {	# not in an && list: set -e would not stop a failing step
	if [ -z "$step" ]; then return 0; fi
	"step_$step" $names
}
for word in "$@"; do
	case " $ALL_STEPS " in
	*" $word "*) run_step; step=$word; names="" ;;
	*)
		[ -z "$step" ] && { echo "error: unknown step $word (steps: $ALL_STEPS)" >&2; exit 1; }
		names="$names $word" ;;
	esac
done
run_step
