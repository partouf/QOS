#!/bin/sh
# sbin/mkfs's ext4 volumes (Src/user/mkfs/ext4_format.h) of many sizes, on
# top of old contents: e2fsck must find nothing wrong, and fs's own code
# makes changes in them at random (ext4_changes_tool), after which e2fsck
# finds nothing wrong either. Needs e2fsprogs, not root.
set -e
cd "$(dirname "$0")/../.."
PATH=$PATH:/usr/sbin:/sbin
DIR=Output/tests/ext4_format
HOST_CXX=${HOST_CXX:-/opt/compiler-explorer/gcc-16.2.0/bin/g++}
HOST_LIB=${HOST_LIB:-/opt/compiler-explorer/gcc-16.2.0/lib64}
if [ -z "$1" ]; then
	mkdir -p $DIR
	tools/tests/ext4_build.sh
	"$HOST_CXX" -std=c++26 -O2 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
		-ISrc/user/mkfs -ISrc/modules/fs -ISrc/cpp/include tools/tests/ext4_format_image.cpp Src/user/mkfs/ext4_format.cpp \
		Src/modules/fs/ext4/ext4_checksums.cpp Src/cpp/common/cpuid.cpp -o $DIR/format_image -Wl,-rpath,"$HOST_LIB"
	rm -f $DIR/*.log
	# sizes in 4KB blocks: the smallest, around the ends of groups and of a
	# block of descriptors, the journal's steps, 200GB, 2TB
	for blocks in 4096 4097 5000 32767 32768 32769 33300 33331 33332 33333 33334 33400 65536 66100 98304 99000 262143 262144 \
		300000 2097152 2097153 2098000 52428800 536870911; do echo $blocks; done | xargs -P 8 -L 1 sh -c \
		'"$0" one "$1" > '$DIR'/"$1".log 2>&1 || echo "FAILED: $1 blocks" >> '$DIR'/"$1".log' "$0"
	cat $DIR/*.log
	for sectors in 32767 4294967296; do
		if $DIR/format_image $DIR/refused.img $sectors x; then echo "FAILED: $sectors sectors not refused"; exit 1; fi
	done
	if grep -q "FAILED\|ERROR" $DIR/*.log; then exit 1; fi
	exit
fi
blocks=$2
image=$DIR/$blocks.img
$DIR/format_image $image $((blocks * 8)) "size $blocks"
checked() {
	e2fsck -fn $image > $image.e2fsck 2>&1 || { echo "FAILED: e2fsck, $1"; head -12 $image.e2fsck; exit 1; }
	if grep -qi "fix\|wrong\|differ" $image.e2fsck; then echo "FAILED: $1"; head -12 $image.e2fsck; exit 1; fi
}
checked "as made"
[ "$(dumpe2fs -h $image 2>/dev/null | sed -n 's/^Filesystem volume name: *//p')" = "size $blocks" ] || { echo "FAILED: the label"; exit 1; }
if [ "$blocks" -le 66100 ]; then
	rm -rf $image.tree
	mkdir -p $image.tree
	Output/tests/ext4_changes_tool run $image $blocks 300
	checked "after changes"
fi
echo "$blocks blocks: good"
rm -rf $image $image.tree
