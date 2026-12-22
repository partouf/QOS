#!/bin/sh
# sbin/mkfs's FAT32 layout (Src/user/mkfs/fat32_format.h) against
# dosfstools: volumes written by mkfs_image (the same sectors mkfs writes)
# into sparse images, of each cluster size mkfs chooses and on a partition
# of a table the partition editor wrote, checked with fsck.fat -n; mtools
# then copies a file onto one and back. Needs fsck.fat (dosfstools) and
# mtools: without them it says so and checks only that it builds.
#
#   tools/tests/fat32_format.sh
set -e
cd "$(dirname "$0")/../.."

HOST_CXX=${HOST_CXX:-/opt/compiler-explorer/gcc-16.2.0/bin/g++}
HOST_LIB=${HOST_LIB:-/opt/compiler-explorer/gcc-16.2.0/lib64}
FLAGS="-std=c++26 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
ATA=Src/modules/ata
MKFS=Src/user/mkfs
DIR=Output/tests/fat32_images
mkdir -p "$DIR"
# shellcheck disable=SC2086
"$HOST_CXX" $FLAGS -I$MKFS tools/tests/mkfs_image.cpp $MKFS/fat32_format.cpp -o Output/tests/mkfs_image \
	-Wl,-rpath,"$HOST_LIB"
# shellcheck disable=SC2086
"$HOST_CXX" $FLAGS -I$ATA tools/tests/partitions_edit.cpp $ATA/partition_editor.cpp $ATA/partition_table.cpp $ATA/mbr.cpp \
	$ATA/gpt.cpp $ATA/crc32.cpp -o Output/tests/partitions_edit -Wl,-rpath,"$HOST_LIB"
FSCK=$(command -v fsck.fat || echo /usr/sbin/fsck.fat)
if [ ! -x "$FSCK" ] || ! command -v mcopy > /dev/null; then
	echo "fat32_format: fsck.fat or mtools missing (dosfstools, mtools): not checked"
	exit 0
fi
export MTOOLS_SKIP_CHECK=1
failed=0

# volume NAME SECTORS LABEL: a whole-image volume, checked
volume() {
	rm -f "$DIR/$1.img"
	truncate -s $(($2 * 512)) "$DIR/$1.img"
	Output/tests/mkfs_image "$DIR/$1.img" 0 "$2" "$3"
	if "$FSCK" -n "$DIR/$1.img" > "$DIR/$1.fsck" 2>&1; then
		echo "fat32_format $1: ok"
	else
		echo "FAILED: fsck.fat $1"; cat "$DIR/$1.fsck"; failed=1
	fi
}

volume small 81920 small	# 40MB: clusters of 1 sector
volume medium 1331200 medium	# 650MB: 8 sectors
volume big 18874368 big		# 9GB: 64 sectors

# Too small for FAT32 (fewer than 65525 clusters): refused
rm -f "$DIR/tiny.img"; truncate -s 30M "$DIR/tiny.img"
if Output/tests/mkfs_image "$DIR/tiny.img" 0 61440 2> /dev/null; then
	echo "FAILED: a 30MB volume was made"; failed=1
fi

# A partition of an MBR the editor wrote: the volume at its offset, its
# label read by mtools, a file copied there and back
rm -f "$DIR/partitioned.img"; truncate -s 64M "$DIR/partitioned.img"
Output/tests/partitions_edit "$DIR/partitioned.img" new mbr
Output/tests/partitions_edit "$DIR/partitioned.img" add 2048 129024 0c
Output/tests/mkfs_image "$DIR/partitioned.img" 2048 129024 qosdata
dd if="$DIR/partitioned.img" of="$DIR/partition.img" bs=512 skip=2048 count=129024 status=none
if "$FSCK" -n "$DIR/partition.img" > "$DIR/partition.fsck" 2>&1; then
	echo "fat32_format partitioned: ok"
else
	echo "FAILED: fsck.fat partitioned"; cat "$DIR/partition.fsck"; failed=1
fi
printf 'hello from mkfs\n' > "$DIR/hello.txt"
mcopy -i "$DIR/partitioned.img@@1M" "$DIR/hello.txt" ::/hello.txt
if [ "$(mtype -i "$DIR/partitioned.img@@1M" ::/hello.txt)" != "hello from mkfs" ] \
	|| ! mlabel -s -i "$DIR/partitioned.img@@1M" :: | grep -q QOSDATA; then
	echo "FAILED: mtools on the partition"; failed=1
fi
exit $failed
