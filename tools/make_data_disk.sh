#!/bin/sh
# Make Output/disk.img (Docs/PartitionedDisk.md): QOS's image from sector 0
# as it is (Output/qos.img: its boot sector, its file system), and past
# what the QOS file system reaches (its sector numbers are 16 bits: from
# sector 65536, 32MB) a FAT32 partition of DATA_MB megabytes (default 64),
# mounted at data for every program: by the line for it added to the
# etc/mounts.conf of the image's copy on this disk. Sector 0 has an
# MBR's layout (Src/boot.asm): QOS's boot code, then this disk's
# signature (random, kept from then on) and its partition table: entry 1
# QOS's file system (active, type 0x7F, sectors 1-65535: all it can
# reach; QOS still boots from sector 0, the entry tells other tools the
# space is taken), entry 2 the FAT32 data partition.
#
# Made once, with a file hello.txt on the data partition. After that only
# the QOS part is written again, so the data stays: run it after every
# build (./compile.sh or ./build.sh), then IMG=Output/disk.img ./run.sh.
# FRESH=1 makes the data partition anew; DISK=path for another file.
# Needs mkfs.fat (dosfstools) and mtools.
set -e
cd "$(dirname "$0")/.."
DISK=${DISK:-Output/disk.img}
DATA_MB=${DATA_MB:-64}
START=65536	# the first sector past the QOS file system's reach
# Sectors per cluster: bigger for a big partition (DATA_MB=114441, the whole
# E-350: FATs of 14MB instead of 900MB, and rewritten less)
if [ "$DATA_MB" -ge 8192 ]; then CLUSTER=${CLUSTER:-64}
elif [ "$DATA_MB" -ge 512 ]; then CLUSTER=${CLUSTER:-8}
else CLUSTER=${CLUSTER:-1}
fi
FAT_BITS=${FAT_BITS:-32}	# 16: a FAT16 data partition instead (up to 256MB with clusters of 4KB)
MKFS_FAT=${MKFS_FAT:-$(command -v mkfs.fat || echo /usr/sbin/mkfs.fat)}
export MTOOLS_SKIP_CHECK=1	# the image has no real geometry

QOS_IMAGE=${QOS_IMAGE:-Output/qos.img}	# the QOS volume to put first (QOS_IMAGE=Output/qos64.img: the 64-bit image)
image_sectors=$(( $(stat -c %s "$QOS_IMAGE") / 512 ))
if [ "$image_sectors" -gt "$START" ]; then
	echo "make_data_disk: $QOS_IMAGE ($image_sectors sectors) is bigger than the QOS file system's reach" >&2
	exit 1
fi
if [ ! -f "$DISK" ] || [ -n "$FRESH" ]; then
	: > "$DISK"
	truncate -s $((START / 2048 + DATA_MB))M "$DISK"
	"$MKFS_FAT" -F "$FAT_BITS" -s "$CLUSTER" -n QOSDATA --offset "$START" "$DISK" $((DATA_MB * 1024)) > /dev/null
	echo "Hello from the data partition" > Output/data_hello.txt
	mcopy -i "$DISK@@$((START * 512))" Output/data_hello.txt ::hello.txt
	rm Output/data_hello.txt
	echo "make_data_disk: $DISK made: QOS, and a ${DATA_MB}MB FAT$FAT_BITS data partition from sector $START"
fi
# The disk's signature before the image's empty one replaces it
signature=$(od -A n -t x4 -j 440 -N 4 "$DISK" | tr -d ' ')
while [ "$signature" = 00000000 ]; do
	signature=$(od -A n -t x4 -N 4 /dev/urandom | tr -d ' ')
done
QOSFS=${QOSFS:-Output/qosfs/qosfs}
volume=$(mktemp Output/data_disk_volume.XXXXXX)
mounts=$(mktemp Output/data_disk_mounts.XXXXXX)
trap 'rm -f "$volume" "$mounts"' EXIT
cp "$QOS_IMAGE" "$volume"
"$QOSFS" "$volume" cat etc/mounts.conf > "$mounts" 2> /dev/null || cp Src/mounts.conf "$mounts"
grep -q '^[[:space:]]*data[[:space:]]' "$mounts" || echo "data mbr 0x$signature 2" >> "$mounts"
"$QOSFS" "$volume" put -c 3 "$mounts" etc/mounts.conf --grow > /dev/null
dd if="$volume" of="$DISK" conv=notrunc status=none
# Signature and entries (the image leaves them empty). CHS fields "past
# 1024 cylinders": LBA only.
python3 -I - "$DISK" "$signature" "$START" $((DATA_MB * 2048)) "$FAT_BITS" <<'PYTHON'
import struct, sys
path, signature, start, sectors, bits = sys.argv[1], int(sys.argv[2], 16), int(sys.argv[3]), int(sys.argv[4]), sys.argv[5]
def entry(status, kind, first, count):
    return bytes([status, 0xFE, 0xFF, 0xFF, kind, 0xFE, 0xFF, 0xFF]) + struct.pack("<II", first, count)
with open(path, "r+b") as disk:
    disk.seek(440)
    disk.write(struct.pack("<IH", signature, 0))
    disk.write(entry(0x80, 0x7F, 1, start - 1))	# QOS: active, an experimental OS's type
    disk.write(entry(0x00, 0x0E if bits == "16" else 0x0C, start, sectors))	# the data: FAT16 or FAT32 with LBA
    disk.write(bytes(32))
PYTHON
echo "make_data_disk: $DISK has QOS from $QOS_IMAGE"
