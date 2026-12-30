#!/bin/sh
# Changes to ext4 volumes (Src/modules/fs/ext4) on images mke2fs makes, with
# several block sizes and features (ext4_changes_tool.cpp says what is done):
# e2fsck must find nothing wrong afterwards, and debugfs read the same files.
# Needs e2fsprogs, not root. The images go to Output/tests/ext4_changes.
#
#   tools/tests/ext4_changes.sh           all of it
#   tools/tests/ext4_changes.sh CASE...   one line of the list at the end
set -e
cd "$(dirname "$0")/../.."
PATH=$PATH:/usr/sbin:/sbin
DIR=Output/tests/ext4_changes
TOOL=Output/tests/ext4_changes_tool
export UBSAN_OPTIONS=print_stacktrace=1
mkdir -p $DIR
if [ -z "$1" ]; then
	tools/tests/ext4_build.sh
fi

# make NAME SIZE MKE2FS-ARGUMENTS...
make() {
	image=$DIR/$1.img
	size=$2
	shift 2
	rm -f "$image"
	mke2fs -q -F -t ext4 "$@" "$image" "$size" > /dev/null 2>&1
}
checked() {
	e2fsck -fn "$image" > "$image.e2fsck" 2>&1 || { echo "FAILED: e2fsck $image"; head -20 "$image.e2fsck"; return 1; }
}
# run NAME SEED STEPS SIZE MKE2FS-ARGUMENTS...
run() {
	seed=$2
	steps=$3
	name=$1
	shift 3
	make "$name" "$@"
	again
}
again() {
	rm -rf "$image.tree" "$image.dump"
	mkdir -p "$image.tree" "$image.dump"
	$TOOL run "$image" "$seed" "$steps"
	checked
	debugfs -R "rdump / $image.dump" "$image" > /dev/null 2>&1
	rmdir "$image.dump/lost+found"
	diff -r --no-dereference "$image.tree" "$image.dump" > "$image.diff" || { echo "FAILED: debugfs reads something else"; head -5 "$image.diff"; return 1; }
}
# files Linux makes and QOS doesn't: with holes, with blocks reserved
sparse() {
	seed=$2
	steps=$3
	mkdir -p $DIR/sparse_tree
	for i in 0 3 5 90 200; do printf 'part %s' $i | dd of=$DIR/sparse_tree/holes bs=4096 seek=$i conv=notrunc status=none; done
	: > $DIR/sparse_tree/reserved
	make "$1" 64M -d $DIR/sparse_tree
	debugfs -w -R "fallocate /reserved 0 99" "$image" > /dev/null 2>&1
	debugfs -w -R "set_inode_field /reserved size 409600" "$image" > /dev/null 2>&1
	again
}
cut() {
	seed=$2
	steps=$3
	cuts=$4
	name=$1
	shift 4
	make "$name" "$@"
	$TOOL cut "$image" "$seed" "$steps" "$cuts"
}
# replayed NAME JOURNAL-OPTIONS PLACE MKE2FS-ARGUMENTS...: a journal as Linux's
# tools write it (ext4_journal_images.py) replayed by fs and by e2fsck: the
# same volume. PLACE: whether the log starts at the journal's start, or runs
# over its end. Blocks of 1KB keep the journal in one piece on the disk, which
# moving and damaging it counts on. (No case for checksums 2 with 32-bit numbers:
# e2fsck takes nothing from what debugfs writes there either)
replayed() {
	name=$1
	journal=$2
	place=$3
	shift 3
	make "$name" 16M "$@"
	python3 -I tools/tests/ext4_journal_images.py write "$image" "$journal" "$place"
	cp "$image" "$image.e2fsck_replay"
	e2fsck -y -E journal_only "$image.e2fsck_replay" > /dev/null 2>&1 || [ $? -eq 1 ]
	$TOOL replay "$image"
	python3 -I tools/tests/ext4_journal_images.py compare "$image" "$image.e2fsck_replay"
	checked
}
grow() {
	count=$2
	name=$1
	shift 2
	make "$name" "$@"
	$TOOL grow "$image" "$count"
	checked
}
damaged() {
	name=$1
	seed=$2
	shift 2
	make "$name" 16M "$@"
	timeout 60 $TOOL damaged "$image" "$seed" 40
}
plain() {
	command=$1
	shift
	make "$@"
	$TOOL "$command" "$image"
	checked
}

if [ -n "$1" ]; then
	"$@"
	exit
fi

rm -f $DIR/*.log
while read -r name rest; do
	[ -n "$name" ] || continue
	echo "$name $rest"
done <<'CASES' | xargs -P "${JOBS:-10}" -L 1 sh -c 'log=$1; shift; "$0" "$@" > Output/tests/ext4_changes/$log.log 2>&1 || echo "FAILED: $*" >> Output/tests/ext4_changes/$log.log' "$0"
default run default 1 1500 64M
small_blocks run small_blocks 2 1500 64M -b 1024
middle_blocks run middle_blocks 3 1500 64M -b 2048
big_blocks run big_blocks 4 300 256M -b 65536
short_descriptors run short_descriptors 5 1000 64M -O ^64bit
short_inodes run short_inodes 6 1000 64M -I 128
stored_seed run stored_seed 7 1000 64M -O metadata_csum_seed
no_checksums run no_checksums 8 1500 64M -O ^metadata_csum
no_checksums_short run no_checksums_short 9 1000 64M -O ^metadata_csum,^64bit
no_journal run no_journal 10 1500 64M -O ^has_journal
no_hash run no_hash 11 1000 64M -O ^dir_index
many_groups run many_groups 12 1000 100M -b 1024 -O ^flex_bg -g 1024
all_superblocks run all_superblocks 13 700 64M -b 1024 -O ^sparse_super,^resize_inode
tight run tight 14 1500 8M -b 1024
sparse sparse sparse 15 600
cut_1 cut cut_1 21 300 60 16M
cut_2 cut cut_2 22 300 60 16M -b 1024
cut_3 cut cut_3 23 300 60 16M -O ^metadata_csum
cut_4 cut cut_4 24 300 60 16M -b 1024 -O ^64bit
cut_5 cut cut_5 25 300 60 16M -O ^metadata_csum,^64bit
replay_plain replayed replay_plain none start -O ^metadata_csum
replay_wide replayed replay_wide none start -b 1024 -O ^metadata_csum,64bit
replay_narrow replayed replay_narrow none start -b 1024 -O ^metadata_csum,^64bit
replay_sums_2 replayed replay_sums_2 2 start -b 1024
replay_sums_3 replayed replay_sums_3 3 start -b 1024
replay_sums_3_narrow replayed replay_sums_3_narrow 3 start -b 1024 -O ^64bit
replay_around replayed replay_around none around -b 1024 -O ^metadata_csum
replay_around_wide replayed replay_around_wide none around -b 1024 -O ^metadata_csum,64bit
grow_1024 grow grow_1024 4000 96M -b 1024 -N 20000
grow_4096 grow grow_4096 5000 96M -N 20000
grow_tea grow grow_tea 1000 64M -b 1024 -E hash_seed=11111111-2222-3333-4444-555555555555
full plain full full 32M
full_small plain full full_small 16M -b 1024
damaged_1 damaged damaged_1 31
damaged_2 damaged damaged_2 32 -O ^metadata_csum
damaged_3 damaged damaged_3 33 -b 4096 -O ^metadata_csum
damaged_4 damaged damaged_4 34 -O ^metadata_csum,^has_journal
failing plain failing failing 16M
failing_no_checksums plain failing failing_no_checksums 16M -b 1024 -O ^metadata_csum
CASES
cat $DIR/*.log
if grep -q "FAILED\|ERROR\|runtime error" $DIR/*.log; then exit 1; fi
