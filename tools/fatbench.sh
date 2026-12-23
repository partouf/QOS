#!/bin/sh
# Measures the module fs on the FAT32 data partition: runs data/test/fatbench
# (Src/user/fatbench) on a fresh copy of the 64-bit test disk in QEMU, typed
# into the shell, and prints its result: per phase the time and what ata's
# sector cache did (Docs/Fat32.md, "Measuring"). The result is also kept as
# Output/ports/fatbench/LABEL.txt, to compare with later ones.
#
#   tools/fatbench.sh [LABEL] [SCALE]    LABEL default "latest", SCALE 1
#
# Needs Output/test64.img with the current parts (QOS_64=1 ./build.sh fs ata
# fatbench, which remakes it) and mtools. Exits with fatbench's exit code
# (the failed checks), 2 if it didn't finish in time.
set -e
cd "$(dirname "$0")/.."
LABEL=${1:-latest}
SCALE=${2:-1}
DIR=Output/ports/fatbench
mkdir -p "$DIR"
cp Output/test64.img "$DIR/run.img"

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
	SCREEN_AFTER='fatbench exited' ./run.sh --headless "$DIR/screen.png" > "$DIR/qemu.log" 2>&1 || true
if ! tr -d '\r' < serial.log | grep -q 'fatbench exited'; then
	echo "fatbench.sh: fatbench didn't finish within 30 s (serial.log, $DIR/screen.png)" >&2
	exit 2
fi
cp serial.log "$DIR/serial.log"

# the data partition's start (the MBR's second entry), for mtools
start=$(python3 -I -c '
import struct, sys
with open(sys.argv[1], "rb") as f:
    mbr = f.read(512)
print(struct.unpack_from("<I", mbr, 446 + 16 + 8)[0])' "$DIR/run.img")
MTOOLS_SKIP_CHECK=1 mtype -i "$DIR/run.img@@$((start * 512))" ::fatbench.txt > "$DIR/$LABEL.txt"
cat "$DIR/$LABEL.txt"
failed=$(sed -n 's/^fatbench: [0-9]* checks, \([0-9]*\) failed$/\1/p' "$DIR/$LABEL.txt")
exit "${failed:-1}"
