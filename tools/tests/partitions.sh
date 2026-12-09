#!/bin/sh
# The partition table reader (Src/modules/ata/partition_table.h) against
# real tables: disk images made with sfdisk (MBR, logical partitions) and
# sgdisk (GPT, a hybrid MBR), some of them damaged on purpose, read by
# partitions_dump and compared with what sfdisk -J reports (expected flags
# per image: partition_table.h). Needs sfdisk, sgdisk and mkfs.fat; the
# images go to Output/tests/partition_images. The cases tables can't be made with
# (EBR loops, overlaps, ...) are in partitions_test.cpp (run.sh).
#
#   tools/tests/partitions.sh
set -e
cd "$(dirname "$0")/../.."

HOST_CXX=${HOST_CXX:-/opt/compiler-explorer/gcc-16.2.0/bin/g++}
HOST_LIB=${HOST_LIB:-/opt/compiler-explorer/gcc-16.2.0/lib64}
FLAGS="-std=c++26 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
ATA=Src/modules/ata
DIR=Output/tests/partition_images
mkdir -p "$DIR"
# shellcheck disable=SC2086
"$HOST_CXX" $FLAGS -I$ATA tools/tests/partitions_dump.cpp $ATA/partition_table.cpp $ATA/mbr.cpp $ATA/gpt.cpp \
	$ATA/crc32.cpp -o Output/tests/partitions_dump -Wl,-rpath,"$HOST_LIB"

SIZE=64M
failed=0

# check NAME EXPECTED FLAGS: Output/tests/partition_images/NAME.img read, compared
# with EXPECTED (an sfdisk -J file, or none: no table)
check() {
	Output/tests/partitions_dump "$DIR/$1.img" > "$DIR/$1.ours.json"
	python3 -I tools/tests/partitions_compare.py "$DIR/$1.ours.json" "$2" "$3" "$1" || failed=1
}

# sfdisk_json NAME: what sfdisk reports for NAME.img, kept as NAME.sfdisk.json
sfdisk_json() {
	sfdisk -J "$DIR/$1.img" > "$DIR/$1.sfdisk.json" 2> /dev/null
	echo "$DIR/$1.sfdisk.json"
}

# fresh NAME: an empty image of SIZE
fresh() {
	rm -f "$DIR/$1.img"
	truncate -s $SIZE "$DIR/$1.img"
}

# put NAME SECTOR FILE: FILE's sector over sector SECTOR of NAME.img (or
# zeros with /dev/zero)
put() {
	dd if="$3" of="$DIR/$1.img" bs=512 seek="$2" count=1 conv=notrunc status=none
}

# MBR: three primaries (the first active), an extended partition with three
# logical ones
fresh mbr
sfdisk -q "$DIR/mbr.img" > /dev/null <<'EOF'
label: dos
,10MiB,c,*
,10MiB,83
,8MiB,7
,,5
,6MiB,83
,6MiB,82
,,83
EOF
check mbr "$(sfdisk_json mbr)" 0

# MBR with a gap in the entries: the numbers stay those of the entries
fresh mbr_gap
sfdisk -q "$DIR/mbr_gap.img" > /dev/null <<'EOF'
label: dos
1: start=2048, size=20480, type=83
3: start=40960, size=20480, type=c
EOF
check mbr_gap "$(sfdisk_json mbr_gap)" 0

# GPT: four partitions with names and the usual types
fresh gpt
sgdisk -n 1:2048:+8M -t 1:EF00 -c 1:"EFI system" -n 2:0:+16M -t 2:8300 -c 2:root \
	-n 3:0:+8M -t 3:0700 -c 3:data -n 4:0:0 -t 4:8200 -c 4:swap "$DIR/gpt.img" > /dev/null
GPT_JSON=$(sfdisk_json gpt)
check gpt "$GPT_JSON" 0

# The primary header destroyed: the backup's partitions (GPT_FROM_BACKUP 1)
cp "$DIR/gpt.img" "$DIR/gpt_no_primary.img"
put gpt_no_primary 1 /dev/zero
check gpt_no_primary "$GPT_JSON" 1

# The primary entry array damaged (its CRC no longer fits): the backup's (1)
cp "$DIR/gpt.img" "$DIR/gpt_bad_array.img"
printf 'X' | dd of="$DIR/gpt_bad_array.img" bs=1 seek=$((2 * 512 + 0x38)) conv=notrunc status=none
check gpt_bad_array "$GPT_JSON" 1

# The backup header destroyed: the primary's, GPT_BACKUP_BAD (2)
cp "$DIR/gpt.img" "$DIR/gpt_no_backup.img"
put gpt_no_backup $(( $(stat -c %s "$DIR/gpt.img") / 512 - 1 )) /dev/zero
check gpt_no_backup "$GPT_JSON" 2

# Both destroyed: no table, GPT_INVALID (4)
cp "$DIR/gpt_no_primary.img" "$DIR/gpt_none.img"
put gpt_none $(( $(stat -c %s "$DIR/gpt.img") / 512 - 1 )) /dev/zero
check gpt_none none 4

# A hybrid MBR (partitions 1 and 3 in the MBR too): still the GPT, HYBRID_MBR (8)
cp "$DIR/gpt.img" "$DIR/hybrid.img"
sgdisk -h 1:3 "$DIR/hybrid.img" > /dev/null
check hybrid "$GPT_JSON" 8

# A real MBR over a GPT disk (the GPT backup still at the end): the MBR wins
fresh plain_mbr
sfdisk -q "$DIR/plain_mbr.img" > /dev/null <<'EOF'
label: dos
,20MiB,83
EOF
cp "$DIR/gpt.img" "$DIR/stale_gpt.img"
put stale_gpt 0 "$DIR/plain_mbr.img"
check stale_gpt "$(sfdisk_json plain_mbr)" 0

# A QOS disk as tools/make_data_disk.sh makes it: QOS's boot code in sector
# 0 with the disk's MBR (entry 1 QOS from sector 1, active, 0x7F; entry 2
# the FAT32 data partition)
DISK="$DIR/data.img" FRESH=1 DATA_MB=40 tools/make_data_disk.sh > /dev/null
check data "$(sfdisk_json data)" 0

# No table: a FAT file system from sector 0, the QOS boot disk (55 AA, empty
# entries), zeros
rm -f "$DIR/fat.img"
mkfs.fat -C "$DIR/fat.img" 32768 > /dev/null
check fat none 0
cp Output/qos.img "$DIR/qos.img"
check qos none 0
fresh zeros
check zeros none 0

exit $failed
