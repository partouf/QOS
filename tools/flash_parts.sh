#!/bin/sh
# Flash built parts onto a QOS machine and keep everything else on it:
# QOS's part of its disk is read from the machine as it is now (probe.py
# --pull: the files put there since its last flash, its own etc), the
# parts are put into that copy, and it is flashed back (probe.py --flash).
# Flashing an image as built (Output/qos64-e350.img) instead would take
# away whatever was put onto the machine since.
#
#   tools/flash_parts.sh PART...   kernel, a module, a program of bin or
#                                  sbin, or a library, by its name as for
#                                  ./build.sh, which builds them first
#
# HOST (192.168.4.109), DISK (4) and MODEL ("OCZ VERTEX PLUS") name the
# machine, the E-350 by default, and so do QOS_64 and QOS_CPU (1, e350),
# which pick the builds (Output/x86_64-e350). The image is kept in
# FLASH_IMAGE (Output/ports/flash_parts.img). DRY=1 makes it without flashing.
#
# Refused: data (the machine's etc is its own) and programs of the data
# partition (tools/probe.py --put); a module or program that imports what
# neither the running machine nor the other parts export, unless the
# kernel is among the parts (FORCE=1 flashes anyway).
set -e

cd "$(dirname "$0")/.."
: "${QOS_64:=1}" "${QOS_CPU:=e350}"
export QOS_64 QOS_CPU
. tools/build_lib.sh

HOST=${HOST:-192.168.4.109}
DISK=${DISK:-4}
MODEL=${MODEL:-OCZ VERTEX PLUS}
FLASH_IMAGE=${FLASH_IMAGE:-Output/ports/flash_parts.img}
QOS_PART_SECTORS=65536	# QOS's part: sector 0 to the data partition (Docs/PartitionedDisk.md)

if [ $# -eq 0 ]; then
	sed -n '2,/^set -e/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'
	exit 2
fi

# file_of PART: "BUILT_FILE PATH QOSFS_OPTIONS" for a part, or an error
file_of() {
	if [ "$1" = kernel ]; then
		echo "$OUT/qkernel.prt QKernel --force"
	elif [ "$1" = data ]; then
		echo "error: data: the machine's etc is its own; put a file with tools/probe.py --put" >&2
		return 1
	elif [ -d "Src/modules/$1" ]; then
		echo "$OUT/$1.prt mods/$1 -m -g 1"
	elif [ -d "Src/user/libraries/$1" ]; then
		echo "$OUT/libraries/lib$1.so lib/lib$1.so -g 4"
	elif [ -d "Src/user/$1" ]; then
		if is_on_data_partition "$1"; then
			echo "error: $1 is on the data partition: tools/probe.py $HOST --put $OUT/$1.prt $(program_file "$1") --executable" >&2
			return 1
		fi
		echo "$OUT/$1.prt $(program_file "$1") -x -g 4"
	else
		echo "error: $1 is no module, program, library or kernel" >&2
		return 1
	fi
}

PARTS="$*"
has_kernel=""
for part in $PARTS; do
	found=$(file_of "$part") || exit 1
	set -- $found
	[ -f "$1" ] || { echo "error: $1 isn't built: QOS_64=$QOS_64 QOS_CPU=$QOS_CPU ./build.sh $part" >&2; exit 1; }
	[ "$part" = kernel ] && has_kernel=1
done

echo "QOS's part of $HOST's disk $DISK"
mkdir -p "$(dirname "$FLASH_IMAGE")"
python3 -I tools/probe.py "$HOST" --pull "$FLASH_IMAGE" --disk "$DISK" --model "$MODEL" --sectors $QOS_PART_SECTORS
# only as far as its last file, table or core file: what --flash writes
used=$("$QOSFS" "$FLASH_IMAGE" ls | awk '$3 ~ /^[0-9]+$/ && $4 ~ /^[0-9]+$/ && $3 + $4 > end {end = $3 + $4} END {print end}')
truncate -s $((used * 512)) "$FLASH_IMAGE"
qosfs_run "$FLASH_IMAGE" check

if [ -z "$has_kernel" ] && [ -z "$FORCE" ]; then
	exports=$(mktemp)
	python3 -I tools/probe.py "$HOST" -e 'local out = {} for index, _ in ipairs(qos.modules()) do for _, e in ipairs(qos.exports(index - 1)) do out[#out + 1] = e.name end end return table.concat(out, "\n")' > "$exports"
	for part in $PARTS; do
		set -- $(file_of "$part")
		$NM -g --defined-only "$1" | awk '{print $3}' >> "$exports"
	done
	missing=""
	for part in $PARTS; do
		set -- $(file_of "$part")
		lacking=$($NM -u "$1" | awk '$2 ~ /^_Z/ {print $2}' | sort -u | grep -vxFf "$exports" || true)
		[ -z "$lacking" ] || { echo "$part imports what $HOST lacks:" >&2; echo "$lacking" | sed 's/^/  /' >&2; missing=1; }
	done
	rm -f "$exports"
	[ -z "$missing" ] || { echo "error: not flashed (FORCE=1 to anyway)" >&2; exit 1; }
fi

for part in $PARTS; do
	set -- $(file_of "$part")
	built=$1; path=$2; shift 2
	echo "  $path:"
	qosfs_run "$FLASH_IMAGE" put "$@" --grow "$built" "$path"
done
qosfs_run "$FLASH_IMAGE" check

if [ -n "$DRY" ]; then
	echo "$FLASH_IMAGE made, not flashed (DRY)"
	exit 0
fi
python3 -I tools/probe.py "$HOST" --flash "$FLASH_IMAGE" --disk "$DISK" --model "$MODEL"
