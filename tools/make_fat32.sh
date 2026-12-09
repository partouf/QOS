#!/bin/sh
# Make the FAT32 test images (Docs/Fat32.md), with the same files as the
# FAT16 ones (tools/fat_test_files.sh). FAT32 needs at least 65525
# clusters, so the images are bigger (sparse: they take little room):
#   Output/fat32.img      40MB, no partitions, clusters of 512 bytes
#   Output/fat32_mbr.img  42MB, an MBR with one FAT32 partition (type 0x0C)
#                         from sector 2048
#   Output/fat32_gpt.img  42MB, a GPT with one "Microsoft basic data"
#                         partition from sector 2048 (as Windows and
#                         Ubuntu make a FAT32 data partition)
#   Output/qos_fat32.img  160MB, no partitions, clusters of 2KB (as the
#                         FAT16 one: test/fattest's cluster boundaries):
#                         QOS's own files (build them first) and the test
#                         files (for test/fattest)
#   Output/qos_fat32_small.img  the same in about 34MB, clusters of 512
#                         bytes, and padding.bin, which leaves about 100KB
#                         free: for filling the volume (test/fattest fill)
# Boot QOS with one as the second disk: FAT=Output/qos_fat32.img ./run.sh.
# The module fs then serves every file from it. After test/fattest,
# fsck.fat -n IMAGE should find nothing to repair.
set -e
cd "$(dirname "$0")/.."
. tools/fat_test_files.sh

# Without partitions
image=Output/fat32.img
: > "$image"
truncate -s 40M "$image"
"$MKFS_FAT" -F 32 -s 1 -n QOSTEST32 -i 32032031 "$image" > /dev/null
put_files "$image"

# With an MBR: one partition from sector 2048 to the end, type 0x0C (FAT32 LBA)
image=Output/fat32_mbr.img
: > "$image"
truncate -s 42M "$image"
echo 'start=2048, type=c' | sfdisk --quiet "$image"
"$MKFS_FAT" -F 32 -s 1 -n QOSMBR32 -i 32032032 --offset 2048 "$image" $((41 * 1024)) > /dev/null
put_files "$image@@1M"

# With a GPT: one Microsoft basic data partition from sector 2048 (the
# backup GPT takes the last 33 sectors)
image=Output/fat32_gpt.img
: > "$image"
truncate -s 42M "$image"
sgdisk -n 1:2048:0 -t 1:0700 -c 1:"qos fat32" "$image" > /dev/null
sectors=$(sgdisk -i 1 "$image" | sed -n 's/^Partition size: \([0-9]*\) sectors.*/\1/p')
"$MKFS_FAT" -F 32 -s 1 -n QOSGPT32 -i 32032033 --offset 2048 "$image" $((sectors / 2)) > /dev/null
put_files "$image@@1M"

image=Output/qos_fat32.img
: > "$image"
truncate -s 160M "$image"
"$MKFS_FAT" -F 32 -s 4 -n QOSSYSTEM32 -i 32032034 "$image" > /dev/null
put_system "$image"

# Close to as small as FAT32 goes with clusters of one sector: for filling
# the volume (test/fattest fill)
image=Output/qos_fat32_small.img
: > "$image"
truncate -s 34M "$image"
"$MKFS_FAT" -F 32 -s 1 -n QOSSMALL32 -i 32032035 "$image" > /dev/null
put_system "$image"
fill_but "$image" 100

for image in Output/fat32.img Output/qos_fat32.img Output/qos_fat32_small.img; do
	fsck.fat -n "$image" > /dev/null || { echo "error: $image: fsck.fat finds problems" >&2; exit 1; }
done
echo "Output/fat32.img:"
mdir -i Output/fat32.img -/ ::/
