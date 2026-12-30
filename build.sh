#!/bin/sh
# Rebuild some parts and put them into the existing images, instead of the
# full build (compile.sh): a module, a program, QKernel or the data files.
#
#   ./build.sh NAME...        a module (Src/modules/NAME) or a program
#                             (Src/user/NAME), by its folder name
#   ./build.sh kernel         QKernel (and the import libraries of its modules)
#   ./build.sh modules        every module      ./build.sh programs   every program
#                             (test programs too)
#   ./build.sh data           the files in etc (DATA_FILES in tools/build_lib.sh)
#                             and etc/trusted_keys (Docs/Signing.md)
#
# Each part is built as compile.sh builds it and put into Output/qos.img
# (made longer if needed) with qosfs, in place if it fits, otherwise in
# free sectors. A program for the data partition (DATA_PROGRAMS,
# TEST_PROGRAMS) is never put there: into the test disk instead, if there is
# one (tools/make_test_disk.sh, Output/test.img). Needs a full build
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
if [ ! -f Output/qos.img ]; then
	echo "error: no Output/qos.img: run ./compile.sh once first" >&2
	exit 1
fi
if [ "$QOS_64" = 1 ]; then
	# the 64-bit image (Docs/LongMode.md), made from the 32-bit one the first
	# time: what isn't rebuilt yet is still the 32-bit image's
	[ -f "$GENERIC_IMAGE" ] || cp Output/qos.img "$GENERIC_IMAGE"
fi
if [ -n "$QOS_CPU" ] && [ ! -f "$IMAGE" ]; then
	# one processor's image (QOS_CPU, tools/build_lib.sh): from the width's,
	# whose programs ./build.sh programs then replaces
	cp "$GENERIC_IMAGE" "$IMAGE"
fi

# A partial build doesn't replace Output/compile_commands.json
COMPILE_DB=Output/obj/build_sh_commands.part
: > "$COMPILE_DB"
check_layering

# put_part PATH PART [-x|-m|-c CLEARANCE|--force...]: into the image
put_part() {
	echo "  $1:"
	put_path=$1; put_name=$2; shift 2
	image_put "$IMAGE" "$put_path" "$put_name" "$@" --grow
}

# exports_of NAME: the symbols of $OUT/libNAME.so (empty if none yet)
exports_of() {
	if [ -f "$OUT/lib$1.so" ]; then
		$NM -D --defined-only "$OUT/lib$1.so" | awk '{print $3}' | sort
	fi
}
CHANGED_EXPORTS=""

# expand the group names, then build every part in the order given
parts=""
for name in "$@"; do
	case $name in
	modules) parts="$parts $MODULES $TEST_MODULES" ;;
	programs) parts="$parts $LIBRARIES $PROGRAMS $DATA_PROGRAMS $TEST_PROGRAMS" ;;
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
		size=$(wc -c < "$OUT/qkernel.prt")
		if [ "$size" -gt 1048576 ]; then	# as compile.sh: it must fit below the boot files
			echo "error: QKernel is $size bytes, it must fit below the boot files (1MB)" >&2
			exit 1
		fi
		# A core file: --force. Stage 2 finds it by name, so it may move.
		put_part QKernel qkernel --force
	elif [ "$part" = data ]; then
		echo Data files
		build_data
		for data_file in $DATA_FILES; do
			put_part "etc/$data_file" "$data_file" -c "$(data_file_clearance "$data_file")"
		done
		put_part etc/trusted_keys trusted_keys -c 0	# clearance 0: Docs/Signing.md
	elif [ -d "Src/modules/$part" ]; then
		echo "Module $part"
		before=$(exports_of "$part")
		build_module "$part"
		[ "$before" = "$(exports_of "$part")" ] || CHANGED_EXPORTS="$CHANGED_EXPORTS $part"
		case " $TEST_MODULES " in
		*" $part "*) if [ -f "$TEST_DISK" ]; then TESTS_CHANGED=1; fi ;;
		*)
			put_part "mods/$part" "$part" -m -c 1
			put_module_files "$IMAGE" "$part" ;;
		esac
	elif [ -d "Src/user/libraries/$part" ]; then
		echo "Library $part"
		build_library "$part"
		put_libraries "$OUT/libraries/lib$part.so"
	elif [ -d "Src/user/$part" ]; then
		echo "Program $part"
		build_program "$part"
		if ! is_on_data_partition "$part"; then
			put_part "$(program_file "$part")" "$part" -x -c 4
		elif [ -f "$TEST_DISK" ]; then
			TESTS_CHANGED=1
		fi
	else
		echo "error: $part is no module (Src/modules/$part), program (Src/user/$part), library (Src/user/libraries/$part), kernel, data, modules or programs" >&2
		exit 1
	fi
done

echo Check
qosfs_run "$IMAGE" check
if [ -n "$TESTS_CHANGED" ]; then
	echo "Test disk"
	tools/make_test_disk.sh
fi

if [ -n "$CHANGED_EXPORTS" ]; then
	echo
	echo "The exports of$CHANGED_EXPORTS changed: rebuild what imports them too"
	echo "(./build.sh modules programs, or ./compile.sh)."
fi
