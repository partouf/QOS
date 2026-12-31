#!/bin/sh
# The partition table reader (Src/modules/ata/partition_table.h) against
# real tables: disk images made with sfdisk (MBR, logical partitions) and
# sgdisk (GPT, a hybrid MBR), some of them damaged on purpose, read by
# partitions_dump and compared with what sfdisk -J reports (expected flags
# per image: partition_table.h). Then the table editor (partition_editor.h,
# through partitions_edit) writes tables, which sgdisk -v and sfdisk -V
# must find without problems and sfdisk -J must read as the reader does.
# Needs sfdisk, sgdisk and mkfs.fat; the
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
# shellcheck disable=SC2086
"$HOST_CXX" $FLAGS -I$ATA tools/tests/partitions_edit.cpp $ATA/partition_editor.cpp $ATA/partition_table.cpp $ATA/mbr.cpp \
	$ATA/gpt.cpp $ATA/crc32.cpp -o Output/tests/partitions_edit -Wl,-rpath,"$HOST_LIB"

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

# The same kinds of table on disks with 4096-byte blocks (NVMe), which the
# tables count in: MBR with logical partitions, GPT, GPT from its backup
check_4k() {
	Output/tests/partitions_dump "$DIR/$1.img" 0 4096 > "$DIR/$1.ours.json"
	python3 -I tools/tests/partitions_compare.py "$DIR/$1.ours.json" "$DIR/$2.sfdisk.json" "$3" "$1" || failed=1
}
# fdisk_4k NAME: NAME.img partitioned by fdisk (sfdisk only knows 512-byte
# sectors in files) with the sfdisk script on standard input; what fdisk
# then says of it goes to NAME.sfdisk.json
fdisk_4k() {
	fresh "$1"
	cat > "$DIR/$1.script"
	printf 'I\n%s\nw\n' "$DIR/$1.script" | LC_ALL=C fdisk -b 4096 "$DIR/$1.img" > "$DIR/$1.fdisk.txt" 2>&1
	rm -f "$DIR/$1.dump"
	printf 'O\n%s\nq\n' "$DIR/$1.dump" | LC_ALL=C fdisk -b 4096 "$DIR/$1.img" >> "$DIR/$1.fdisk.txt" 2>&1
	python3 -I tools/tests/partitions_dump_json.py "$DIR/$1.dump" > "$DIR/$1.sfdisk.json"
}
fdisk_4k mbr_4k <<'EOF'
label: dos
start=256, size=2560, type=c, bootable
start=2816, size=2560, type=83
start=5376, size=8192, type=5
start=5632, size=1536, type=83
start=7424, size=2048, type=83
EOF
check_4k mbr_4k mbr_4k 0
fdisk_4k gpt_4k <<'EOF'
label: gpt
start=256, size=2048, type=C12A7328-F81F-11D2-BA4B-00A0C93EC93B, name="EFI system"
start=2304, size=4096, type=0FC63DAF-8483-4772-8E79-3D69D8477DE4, name="root"
start=6400, size=8192, type=0657FD6D-A4AB-43C4-84E5-0933C84B4F4F, name="swap"
EOF
check_4k gpt_4k gpt_4k 0
cp "$DIR/gpt_4k.img" "$DIR/gpt_4k_no_primary.img"
put gpt_4k_no_primary 8 /dev/zero
check_4k gpt_4k_no_primary gpt_4k 1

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

# Tables the editor wrote: edit NAME COMMAND ARGS... on NAME.img
edit() {
	name=$1; shift
	Output/tests/partitions_edit "$DIR/$name.img" "$@" || { echo "FAILED: partitions_edit $name $*"; failed=1; }
}
# sgdisk_ok NAME: sgdisk -v finds no problems
sgdisk_ok() {
	sgdisk -v "$DIR/$1.img" | grep -q "No problems found" || { echo "FAILED: sgdisk -v $1"; sgdisk -v "$DIR/$1.img"; failed=1; }
}
# sfdisk_ok NAME: sfdisk -V finds no problems
sfdisk_ok() {
	sfdisk -V "$DIR/$1.img" > /dev/null 2>&1 || { echo "FAILED: sfdisk -V $1"; sfdisk -V "$DIR/$1.img"; failed=1; }
}
LINUX=0FC63DAF-8483-4772-8E79-3D69D8477DE4
BASIC_DATA=EBD0A0A2-B9E5-4433-87C0-68B6B72699C7

# A new GPT on a blank disk, two partitions with names
fresh written_gpt
edit written_gpt new gpt
edit written_gpt add 2048 20480 $LINUX first
edit written_gpt add 22528 40960 $BASIC_DATA "second one"
sgdisk_ok written_gpt
check written_gpt "$(sfdisk_json written_gpt)" 0

# sgdisk's GPT changed: partition 2 removed, another in its place, 4's type
cp "$DIR/gpt.img" "$DIR/written_gpt_changed.img"
edit written_gpt_changed remove 2
edit written_gpt_changed add 18432 16384 $BASIC_DATA replaced
edit written_gpt_changed type 4 $LINUX
edit written_gpt_changed active 1
sgdisk_ok written_gpt_changed
check written_gpt_changed "$(sfdisk_json written_gpt_changed)" 0

# The primary GPT destroyed, restored by a change
cp "$DIR/gpt_no_primary.img" "$DIR/written_gpt_restored.img"
edit written_gpt_restored type 3 $LINUX
sgdisk_ok written_gpt_restored
check written_gpt_restored "$(sfdisk_json written_gpt_restored)" 0

# A new MBR on a blank disk: an active FAT32 partition and a Linux one
fresh written_mbr
edit written_mbr new mbr
edit written_mbr add 2048 20480 0c "" active
edit written_mbr add 22528 40960 83
sfdisk_ok written_mbr
check written_mbr "$(sfdisk_json written_mbr)" 0

# sfdisk's MBR with logical partitions: entry 4 used for a new primary is
# refused (the extended partition takes the rest), a type and the active
# flag changed; the logical partitions stay
cp "$DIR/mbr.img" "$DIR/written_mbr_logical.img"
if Output/tests/partitions_edit "$DIR/written_mbr_logical.img" add 120000 100 83 2> /dev/null; then
	echo "FAILED: written_mbr_logical: a partition over the extended one"; failed=1
fi
edit written_mbr_logical type 3 83
edit written_mbr_logical active 2
sfdisk_ok written_mbr_logical
check written_mbr_logical "$(sfdisk_json written_mbr_logical)" 0

# A GPT replaced by an MBR: sgdisk must no longer see a GPT
cp "$DIR/gpt.img" "$DIR/written_gpt_to_mbr.img"
edit written_gpt_to_mbr new mbr
edit written_gpt_to_mbr add 2048 4096 83
sfdisk_ok written_gpt_to_mbr
check written_gpt_to_mbr "$(sfdisk_json written_gpt_to_mbr)" 0
if sgdisk -v "$DIR/written_gpt_to_mbr.img" 2>&1 | grep -q "GPT: present"; then
	echo "FAILED: written_gpt_to_mbr: a GPT is still found"; failed=1
fi

# The same on disks with 4096-byte blocks, judged by fdisk
judge_4k() {
	rm -f "$DIR/$1.dump"
	printf 'v\nO\n%s\nq\n' "$DIR/$1.dump" | LC_ALL=C fdisk -b 4096 "$DIR/$1.img" > "$DIR/$1.fdisk.txt" 2>&1
	grep -q "No errors detected" "$DIR/$1.fdisk.txt" || { echo "FAILED: fdisk's v $1"; cat "$DIR/$1.fdisk.txt"; failed=1; }
	python3 -I tools/tests/partitions_dump_json.py "$DIR/$1.dump" > "$DIR/$1.sfdisk.json"
	check_4k "$1" "$1" 0
}
export BLOCK_BYTES=4096
fresh written_gpt_4k
edit written_gpt_4k new gpt
edit written_gpt_4k add 2048 20480 $LINUX first
edit written_gpt_4k add 22528 40960 $BASIC_DATA "second one"
judge_4k written_gpt_4k
cp "$DIR/gpt_4k_no_primary.img" "$DIR/written_gpt_4k_restored.img"
edit written_gpt_4k_restored type 3 $LINUX
judge_4k written_gpt_4k_restored
fresh written_mbr_4k
edit written_mbr_4k new mbr
edit written_mbr_4k add 2048 20480 0c "" active
edit written_mbr_4k add 22528 40960 83
judge_4k written_mbr_4k
cp "$DIR/mbr_4k.img" "$DIR/written_mbr_4k_logical.img"
edit written_mbr_4k_logical type 2 7
judge_4k written_mbr_4k_logical
cp "$DIR/gpt_4k.img" "$DIR/written_gpt_4k_to_mbr.img"
edit written_gpt_4k_to_mbr new mbr
edit written_gpt_4k_to_mbr add 2048 4096 83
judge_4k written_gpt_4k_to_mbr
if Output/tests/partitions_edit "$DIR/written_mbr_4k.img" add 70001 800 83 2> /dev/null; then
	echo "FAILED: written_mbr_4k: a partition of parts of blocks"; failed=1
fi

exit $failed
