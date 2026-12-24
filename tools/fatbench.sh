#!/bin/sh
# Measures the module fs on a FAT32 data partition: runs data/test/fatbench
# (Src/user/fatbench) in QEMU on a disk of its own (the 64-bit image
# Output/qos64.img, then a fresh data partition with only fatbench on it),
# typed into the shell, and prints its result: per phase the time and what
# ata's sector cache did (Docs/Fat32.md, "Measuring"). The result is also
# kept as Output/ports/fatbench/LABEL.txt, to compare with later ones.
#
#   tools/fatbench.sh [LABEL] [SCALE]    LABEL default "latest", SCALE 1
#
# The data partition: DATA_MB megabytes (default 1024; FAT_BITS=16 for FAT16,
# then at most 256MB) with clusters of
# CLUSTER sectors (default 8, 4KB: what mkfs.fat gives such a partition;
# the E-350's has 64). The disk on AHCI (CONTROLLER=ahci, the default: as
# on the E-350 and the installed QEMU) or IDE (CONTROLLER=ide). Needs Output/qos64.img and fatbench built
# (QOS_64=1 ./build.sh fs ata fatbench), mkfs.fat and mtools. Exits with
# fatbench's exit code (the failed checks), 2 if it didn't finish in time.
set -e
cd "$(dirname "$0")/.."
LABEL=${1:-latest}
SCALE=${2:-1}
DIR=Output/ports/fatbench
DATA_MB=${DATA_MB:-1024}
CLUSTER=${CLUSTER:-8}
CONTROLLER=${CONTROLLER:-ahci}
case $CONTROLLER in
ahci) controller_option=--ahci ;;
ide) controller_option= ;;
*) echo "fatbench.sh: CONTROLLER is ahci or ide" >&2; exit 1 ;;
esac
mkdir -p "$DIR"
DISK="$DIR/run.img" FRESH=1 FAT_BITS=${FAT_BITS:-32} DATA_MB=$DATA_MB CLUSTER=$CLUSTER QOS_IMAGE=Output/qos64.img \
	tools/make_data_disk.sh > /dev/null
data=$((65536 * 512))	# where make_data_disk.sh puts the data partition
export MTOOLS_SKIP_CHECK=1
mmd -i "$DIR/run.img@@$data" ::/test
mcopy -i "$DIR/run.img@@$data" Output/x86_64/fatbench.prt ::/test/fatbench
python3 -I tools/fat_mark_executable.py "$DIR/run.img@@$data" test > /dev/null

# the command as QEMU's sendkey names
command="data/test/fatbench $SCALE > /data/fatbench.txt"
keys=$(printf '%s' "$command" | sed 's/./&\n/g' | while IFS= read -r c; do
	case $c in
	' ') echo spc ;;
	/) echo slash ;;
	'>') echo shift-dot ;;
	.) echo dot ;;
	*) echo "$c" ;;
	esac
done | tr '\n' ' ')

QOS_64=1 IMG="$DIR/run.img" WAIT=30 KEYS_AFTER='Running bin/sh' KEYS="$keys ret" \
	SCREEN_AFTER='fatbench exited' ./run.sh $controller_option --headless "$DIR/screen.png" > "$DIR/qemu.log" 2>&1 || true
if ! tr -d '\r' < serial.log | grep -q 'fatbench exited'; then
	echo "fatbench.sh: fatbench didn't finish within 30 s (serial.log, $DIR/screen.png)" >&2
	exit 2
fi
cp serial.log "$DIR/serial.log"

{
	echo "data partition: ${DATA_MB}MB FAT${FAT_BITS:-32}, clusters of $CLUSTER sectors, on $CONTROLLER"
	mtype -i "$DIR/run.img@@$data" ::fatbench.txt
} > "$DIR/$LABEL.txt"
cat "$DIR/$LABEL.txt"
failed=$(sed -n 's/^fatbench: [0-9]* checks, \([0-9]*\) failed$/\1/p' "$DIR/$LABEL.txt")
exit "${failed:-1}"
