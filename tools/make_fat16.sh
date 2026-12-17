#!/bin/sh
# Make the FAT16 test images (Docs/Fat16.md), with the same files in all
# (tools/fat_test_files.sh):
#   Output/fat16.img      16MB, no partitions (what mkfs.fat on a file makes)
#   Output/fat16_mbr.img  18MB, an MBR with one FAT16 partition (type 0x06)
#                         from sector 2048
#   Output/qos_fat16.img  16MB, no partitions: QOS's own files (mods/, bin/,
#                         test/, etc/ as in Output/qos.img, from the built
#                         parts Output/*.prt: build them first), plus the
#                         test files (for test/fattest)
#   Output/qos_fat16_small.img  the same in 12MB, clusters of 512
#                         bytes, and padding.bin, which leaves about 100KB
#                         free: little enough to fill (test/fattest fill)
# Boot QOS with one as the second disk: FAT=Output/fat16.img ./run.sh. The
# module fs then serves every file from it (Docs/Fat16.md).
set -e
cd "$(dirname "$0")/.."
. tools/fat_test_files.sh

# Without partitions
image=Output/fat16.img
: > "$image"
truncate -s 16M "$image"
"$MKFS_FAT" -F 16 -n QOSTEST -i 51051051 "$image" > /dev/null
put_files "$image"

# With an MBR: one partition from sector 2048 to the end, type 0x06
image=Output/fat16_mbr.img
: > "$image"
truncate -s 18M "$image"
echo 'start=2048, type=6' | sfdisk --quiet "$image"
"$MKFS_FAT" -F 16 -n QOSMBR -i 51051052 --offset 2048 "$image" $((17 * 1024)) > /dev/null	# KB: the partition, to the end
put_files "$image@@1M"

image=Output/qos_fat16.img
: > "$image"
truncate -s 16M "$image"
"$MKFS_FAT" -F 16 -n QOSSYSTEM -i 51051053 "$image" > /dev/null
put_system "$image"

# Small, with clusters of one sector, for filling the volume (test/fattest
# fill): 12MB, room for QOS's modules and programs (over 6MB; FAT16
# needs 4085 clusters at least)
image=Output/qos_fat16_small.img
: > "$image"
truncate -s 12M "$image"
"$MKFS_FAT" -F 16 -s 1 -n QOSSMALL -i 51051054 "$image" > /dev/null
put_system "$image"
fill_but "$image" 100

echo "Output/fat16.img and Output/fat16_mbr.img:"
mdir -i Output/fat16.img -/ ::/
