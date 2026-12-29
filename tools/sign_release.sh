#!/bin/sh
# tools/sign_release.sh IMAGE: sign everything on a release image that
# QKernel checks with the release key (Docs/Signing.md): every module
# (mods/), program (bin/, sbin/) and library (lib/), in place, keeping each
# file's flags and clearance. Asks the release key's passphrase once. Build
# the image with QOS_RELEASE=1 first (QKernel, etc/trusted_keys).
#
# Refuses an image with mods/probe or sbin/probed: raw disk access exists
# only on development images (qossign never signs them with a release key).
#
# QOS_SIGNING_KEYS=directory: the keys (default ~/.config/qos/signing);
# QOSFS, QOSSIGN: the tools (default Output/qosfs/qosfs, Output/qossign/qossign).
set -e
cd "$(dirname "$0")/.."

if [ $# -ne 1 ] || [ ! -f "$1" ]; then
	sed -n '2,/^set -e/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'
	exit 2
fi
IMAGE=$1
QOSFS=${QOSFS:-Output/qosfs/qosfs}
QOSSIGN=${QOSSIGN:-Output/qossign/qossign}
RELEASE_KEY=${QOS_SIGNING_KEYS:-$HOME/.config/qos/signing}/release.key
if [ ! -x "$QOSSIGN" ]; then
	cmake -S tools/qossign -B Output/qossign -G Ninja > /dev/null && cmake --build Output/qossign > /dev/null
fi
if [ ! -f "$RELEASE_KEY" ]; then
	echo "error: no release key $RELEASE_KEY (make one: $QOSSIGN keygen release $RELEASE_KEY)" >&2
	exit 1
fi
for raw in mods/probe sbin/probed; do
	if "$QOSFS" "$IMAGE" cat "$raw" > /dev/null 2>&1; then
		echo "error: $IMAGE has $raw, which a release image must not have: $QOSFS $IMAGE rm $raw" >&2
		exit 1
	fi
done

WORK=Output/sign_release
mkdir -p "$WORK"
LIST=$WORK/files	# per file: DIRECTORY NAME FLAGS CLEARANCE
: > "$LIST"
for directory in mods bin sbin lib; do
	"$QOSFS" "$IMAGE" ls "$directory" 2>/dev/null | awk -v dir="$directory" '
		NR > 2 && NF >= 6 {
			flags = ""
			if ($1 ~ /x/) flags = flags " -x"
			if ($1 ~ /m/) flags = flags " -m"
			if (dir == "lib" || flags != "") print dir, $6, $2, flags
		}' >> "$LIST"
done
set --
while read -r directory name clearance flags; do
	"$QOSFS" "$IMAGE" get "$directory/$name" "$WORK/$directory.$name" > /dev/null
	set -- "$@" "$WORK/$directory.$name"
done < "$LIST"
echo "Signing $# files with $RELEASE_KEY"
"$QOSSIGN" sign "$RELEASE_KEY" "$@"
# bin/linux again, with the permission it hands on (tools/build_lib.sh, signing_options)
if [ -f "$WORK/bin.linux" ]; then
	"$QOSSIGN" sign --allow-jit "$RELEASE_KEY" "$WORK/bin.linux"
fi
while read -r directory name clearance flags; do
	# shellcheck disable=SC2086
	"$QOSFS" "$IMAGE" put $flags -g "$clearance" --grow "$WORK/$directory.$name" "$directory/$name" > /dev/null
done < "$LIST"
"$QOSFS" "$IMAGE" check
