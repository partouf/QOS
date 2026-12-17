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
set -e

cd "$(dirname "$0")"
. tools/build_lib.sh

COMPILE_DB=Output/obj/compile_commands.part
: > "$COMPILE_DB"
POSIX_LIBRARY_REBUILD=1	# Output/libposix.a once, with the rest (build_program)

check_layering

echo Standard prefixed parts
$NASM $INC Src/boot.asm -o Output/boot.prt
$NASM $INC Src/vdir.asm -o Output/vdir.prt	# empty: qosfs adds the directories

echo Core
$NASM $INC Src/Root/corefile.asm -o Output/corefile.prt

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
build_kernel

# QKernel follows QCore2 on the disk. Stage 2 reads it through BiosDisk,
# across tracks and heads, to 1MB; with its .bss it must end below the
# boot files at 2MB (qkernel.ld checks that, this only the file).
QKERNEL_SECTOR=$((QCORE2_SECTOR + QCORE2_SECTORS))
sectors qkernel
QKERNEL_SIZE=$size; QKERNEL_SECTORS=$count
echo "  QKernel: $QKERNEL_SIZE bytes, $QKERNEL_SECTORS sectors from sector $QKERNEL_SECTOR"
if [ "$QKERNEL_SIZE" -gt 1048576 ]; then
	echo "error: QKernel is $QKERNEL_SIZE bytes, it must fit below the boot files (1MB)" >&2
	exit 1
fi

# Modules are built first: programs link against their import libraries
echo Modules
for module in $MODULES; do
	build_module "$module"
done

echo Libraries for programs
for library in $LIBRARIES; do
	build_library "$library"
done

echo Programs
for program in $PROGRAMS $DATA_PROGRAMS $TEST_PROGRAMS; do	# the last two only for tools/make_test_disk.sh
	build_program "$program"
done
cmake_compile_commands

echo Data files
build_data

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
# table and 65535 sectors on the disk.
echo Files
DIRECTORIES="bin sbin mods etc lib"
qosfs_run Output/qos.img mkdir $DIRECTORIES --grow
for program in $PROGRAMS; do
	image_put Output/qos.img "$(program_file "$program")" "$program" -x -g 4 --grow
done
for module in $MODULES; do
	image_put Output/qos.img "mods/$module" "$module" -m -g 1 --grow
done
for data_file in $DATA_FILES; do
	image_put Output/qos.img "etc/$data_file" "$data_file" -g 4 --grow
done
for sshd_file in $SSHD_FILES; do
	image_put Output/qos.img "etc/$sshd_file" "$sshd_file" -g "$SSHD_GROUP" --grow
done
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
# by ./ports.sh --programs) into bin/; test/ ones only on the test disk
# (tools/make_test_disk.sh)
for recipe in ports/*.sh; do
	for pair in $(sed -n 's/^PORT_PROGRAMS="\(.*\)"/\1/p' "$recipe"); do
		path=${pair#*:}
		case $path in test/*) continue ;; */*) ;; *) path="bin/$path" ;; esac
		name=${path##*/}
		if [ -f "Output/$name.prt" ]; then
			echo "  $path:"
			image_put Output/qos.img "$path" "$name" -x -g 4 --grow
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
