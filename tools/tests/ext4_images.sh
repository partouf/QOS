#!/bin/sh
# The ext4 reader (Src/modules/fs/ext4) against images mke2fs makes from a
# directory (-d), with several block sizes and features: every file,
# directory and link compared with the original (ext4_image.cpp), the
# volumes it must refuse, and damaged ones. Needs e2fsprogs, not root. The
# images go to Output/tests/ext4.
#
#   tools/tests/ext4_images.sh           all of it
#   tools/tests/ext4_images.sh CASE...   one case of the list at the end, after a whole run
set -e
cd "$(dirname "$0")/../.."
HOST_CXX=${HOST_CXX:-/opt/compiler-explorer/gcc-16.2.0/bin/g++}
HOST_LIB=${HOST_LIB:-/opt/compiler-explorer/gcc-16.2.0/lib64}
PATH=$PATH:/usr/sbin:/sbin
DIR=Output/tests/ext4
TREE=$DIR/tree
TOOL=Output/tests/ext4_image
mkdir -p "$DIR"
if [ -z "$1" ]; then
"$HOST_CXX" -std=c++26 -O2 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
	-ISrc/modules/fs -ISrc/cpp/include tools/tests/ext4_image.cpp Src/modules/fs/ext4/*.cpp -o $TOOL -Wl,-rpath,"$HOST_LIB"

if [ ! -d $TREE ]; then
	mkdir -p $TREE/sub/deeper $TREE/big $TREE/empty
	echo "hello ext4" > $TREE/hello.txt
	: > $TREE/nothing
	echo deep > $TREE/sub/deeper/deep.txt
	printf '#!/bin/sh\n' > $TREE/program && chmod 755 $TREE/program
	head -c 4096 /dev/urandom > $TREE/one_block
	head -c 3000001 /dev/urandom > $TREE/large
	ln -s hello.txt $TREE/link
	ln -s "sub/$(printf 'x%.0s' $(seq 100))" $TREE/long_link
	ln -s "$(printf 'y%.0s' $(seq 59))" $TREE/link_59
	ln -s "$(printf 'z%.0s' $(seq 60))" $TREE/link_60
	ln $TREE/hello.txt $TREE/sub/hard
	touch "$TREE/$(printf 'n%.0s' $(seq 255))" "$TREE/a b ü"
	for i in $(seq 1500); do echo "$i" > "$TREE/big/file number $i"; done
	# holes: an extent tree with blocks of its own
	for i in $(seq 0 3 1500); do printf 'part %s' "$i" | dd of=$TREE/holes bs=4096 seek="$i" conv=notrunc status=none; done
fi
fi

# Each case is a job of its own, JOBS at a time; its output in NAME.log
JOBS=${JOBS:-6}
# make NAME SIZE MKE2FS-ARGUMENTS...
make() {
	image=$DIR/$1.img
	size=$2
	shift 2
	rm -f "$image"
	mke2fs -q -F -t ext4 "$@" -d $TREE "$image" "$size" > /dev/null 2>&1
}
compare() {
	name=$1
	make "$@"
	$TOOL compare "$DIR/$name.img" $TREE
}
# refuse NAME EXPECTED
refuse() {
	result=$($TOOL open "$DIR/$1.img")
	if [ "$result" = "$2" ]; then echo "$1: $result, as it should"; else echo "FAILED: $1: $result, not $2"; return 1; fi
}

hashed() {
	make "$1" 64M -b "$2"
	e2fsck -fyD "$DIR/$1.img" > /dev/null 2>&1 || test $? -eq 1
	debugfs -R "htree /big" "$DIR/$1.img" 2> /dev/null | grep -q "Root node" || { echo "FAILED: /big isn't hashed"; return 1; }
	$TOOL compare "$DIR/$1.img" $TREE
}
# reserved blocks read as zeros
reserved() {
	make reserved 64M
	debugfs -w -R "fallocate /nothing 0 9" $DIR/reserved.img > /dev/null 2>&1
	debugfs -w -R "set_inode_field /nothing size 40960" $DIR/reserved.img > /dev/null 2>&1
	mkdir -p $DIR/reserved_tree
	cp -a $TREE/. $DIR/reserved_tree/
	truncate -s 40960 $DIR/reserved_tree/nothing
	touch -r $TREE/nothing $DIR/reserved_tree/nothing
	$TOOL compare $DIR/reserved.img $DIR/reserved_tree
}
# a time past 2038 (mke2fs -d leaves its extra bits out)
late() {
	make late 64M
	debugfs -w -R "set_inode_field /one_block mtime 20400102030405" $DIR/late.img > /dev/null 2>&1
	mkdir -p $DIR/late_tree
	cp -a $TREE/. $DIR/late_tree/
	touch -d '2040-01-02 03:04:05 UTC' $DIR/late_tree/one_block
	$TOOL compare $DIR/late.img $DIR/late_tree
}
refused() {
	case $1 in
	unclean) make unclean 64M && debugfs -w -R "feature needs_recovery" $DIR/unclean.img > /dev/null 2>&1 && refuse unclean "needs recovery" ;;
	inline) make inline 64M -O inline_data && refuse inline "not supported" ;;
	ext2) rm -f $DIR/ext2.img && mke2fs -q -F -t ext2 $DIR/ext2.img 16M && refuse ext2 "not supported" ;;
	cut) make cut 64M && truncate -s 40M $DIR/cut.img && refuse cut "past the end" ;;
	superblock) make superblock 64M &&
		printf 'X' | dd of=$DIR/superblock.img bs=1 seek=$((1024 + 0x78)) conv=notrunc status=none && refuse superblock "damaged" ;;
	zeros) rm -f $DIR/zeros.img && truncate -s 1M $DIR/zeros.img && refuse zeros "no superblock" ;;
	esac
}
# damaged NAME SEED MKE2FS-ARGUMENTS...
damaged() {
	name=$1
	seed=$2
	shift 2
	make "$name" 32M "$@"
	$TOOL damage "$DIR/$name.img" "$seed" 25
}

if [ -n "$1" ]; then
	"$@"
	exit
fi

rm -f $DIR/*.log
while read -r name rest; do
	[ -n "$name" ] || continue
	echo "$name $rest"
done <<'CASES' | xargs -P "$JOBS" -L 1 sh -c 'log=$1; shift; "$0" "$@" > Output/tests/ext4/$log.log 2>&1 || echo "FAILED: $*" >> Output/tests/ext4/$log.log' "$0"
default compare default 64M
small_blocks compare small_blocks 64M -b 1024
middle_blocks compare middle_blocks 64M -b 2048
big_blocks compare big_blocks 256M -b 65536
short_descriptors compare short_descriptors 64M -O ^64bit
short_inodes compare short_inodes 64M -I 128
stored_seed compare stored_seed 64M -O metadata_csum_seed
no_checksums compare no_checksums 64M -O ^metadata_csum
old_checksums compare old_checksums 64M -O ^metadata_csum,uninit_bg
no_journal compare no_journal 64M -O ^has_journal
many_groups compare many_groups 600M -b 1024 -O ^flex_bg
hashed_1024 hashed hashed_1024 1024
hashed_4096 hashed hashed_4096 4096
reserved reserved
late late
unclean refused unclean
inline refused inline
ext2 refused ext2
cut refused cut
superblock refused superblock
zeros refused zeros
damaged_1 damaged damaged_1 1 -b 1024
damaged_2 damaged damaged_2 2
damaged_3 damaged damaged_3 3 -O ^metadata_csum
damaged_4 damaged damaged_4 4 -b 1024 -O ^metadata_csum
CASES
cat $DIR/*.log
if grep -q "FAILED\|ERROR" $DIR/*.log; then exit 1; fi
