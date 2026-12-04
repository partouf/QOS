#!/bin/sh
# Rebuild some parts and put them into the existing images, instead of the
# full build (compile.sh): a module, a program, QKernel or the data files.
#
#   ./build.sh NAME...        a module (Src/modules/NAME) or a program
#                             (Src/user/NAME), by its folder name
#   ./build.sh kernel         QKernel (and the import libraries of its modules)
#   ./build.sh modules        every module      ./build.sh programs   every program
#   ./build.sh data           the files in etc (Src/motd.txt, Src/fstest.dat)
#
# Each part is built as compile.sh builds it and put into Output/qos.img
# (made longer if needed) and Output/floppy.img (1.44MB, no longer) with
# qosfs, in place if it fits, otherwise in free sectors. Needs a full build
# first (the images, the import libraries). Changes to anything else
# (stage 1 or 2, the boot sector, Src/cpp/common, qos/abi, the build
# scripts, ...) need ./compile.sh: see CLAUDE.md, "Which build".
#
# Note: the data files are put back as in Src/, so the motd counter and
# fstest's changes start over; the other parts leave the files alone.
set -e

cd "$(dirname "$0")"
. tools/build_lib.sh

if [ $# -eq 0 ]; then
	sed -n '2,/^set -e/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'
	exit 2
fi
for image in Output/qos.img Output/floppy.img; do
	if [ ! -f "$image" ]; then
		echo "error: no $image: run ./compile.sh once first" >&2
		exit 1
	fi
done

# A partial build doesn't replace Output/compile_commands.json
COMPILE_DB=Output/obj/build_sh_commands.part
: > "$COMPILE_DB"
check_layering

# put_both PATH PART [-x|--force]: into both images
put_both() {
	echo "  $1:"
	image_put Output/qos.img "$1" "$2" ${3:+"$3"} --grow
	image_put Output/floppy.img "$1" "$2" ${3:+"$3"}
}

# exports_of NAME: the symbols of Output/libNAME.so (empty if none yet)
exports_of() {
	if [ -f "Output/lib$1.so" ]; then
		$NM -D --defined-only "Output/lib$1.so" | awk '{print $3}' | sort
	fi
}
CHANGED_EXPORTS=""

# expand the group names, then build every part in the order given
parts=""
for name in "$@"; do
	case $name in
	modules) parts="$parts $MODULES" ;;
	programs) parts="$parts $PROGRAMS" ;;
	*) parts="$parts $name" ;;
	esac
done

for part in $parts; do
	if [ "$part" = kernel ]; then
		echo QKernel
		before=""
		for kernel_module in $KERNEL_MODULES; do before="$before$(exports_of "$kernel_module")"; done
		build_kernel
		after=""
		for kernel_module in $KERNEL_MODULES; do after="$after$(exports_of "$kernel_module")"; done
		[ "$before" = "$after" ] || CHANGED_EXPORTS="$CHANGED_EXPORTS $KERNEL_MODULES"
		size=$(wc -c < Output/qkernel.prt)
		if [ "$size" -gt 65535 ]; then
			echo "error: QKernel is $size bytes, the QOS format allows 65535" >&2
			exit 1
		fi
		# A core file: --force. Stage 2 finds it by name, so it may move.
		put_both QKernel qkernel --force
	elif [ "$part" = data ]; then
		echo Data files
		build_data
		for data_file in $DATA_FILES; do
			put_both "etc/$data_file" "$data_file"
		done
	elif [ -d "Src/modules/$part" ]; then
		echo "Module $part"
		before=$(exports_of "$part")
		build_module "$part"
		[ "$before" = "$(exports_of "$part")" ] || CHANGED_EXPORTS="$CHANGED_EXPORTS $part"
		put_both "mods/$part" "$part"
	elif [ -d "Src/user/$part" ]; then
		echo "Program $part"
		build_program "$part" "Src/user/$part"
		put_both "bin/$(program_file "$part")" "$part" -x
	else
		echo "error: $part is no module (Src/modules/$part), program (Src/user/$part), kernel, data, modules or programs" >&2
		exit 1
	fi
done

echo Check
qosfs_run Output/qos.img check
qosfs_run Output/floppy.img check

if [ -n "$CHANGED_EXPORTS" ]; then
	echo
	echo "The exports of$CHANGED_EXPORTS changed: rebuild what imports them too"
	echo "(./build.sh modules programs, or ./compile.sh)."
fi
