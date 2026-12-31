#!/bin/sh
# Stages the package qos-system (Docs/Packages.md, "System files"): QKernel
# and the modules from the build (QOS_64=1: Output/x86_64), installed through
# sbin/update and used from the next boot. The programs of sbin/ are a
# package of their own (tools/pkg_stage_sbin.sh): they may need the new
# modules running. QKernel is signed here (the build doesn't).
# Then publish it: tools/pkg_publish.py qos-system VERSION DIR ...
#   QOS_64=1 tools/pkg_stage_system.sh [DIR]   (default Output/ports/pkg/ports-stage/qos-system)
# SIGNING_KEY: the key for QKernel (default: the development key)
#
# Never in it, since a machine may be without it on purpose: probe (raw
# access over the network, not on a release image). Nor in mods/ the drivers a
# machine may lack the device of: packages of their own
# (tools/pkg_stage_drivers.sh), the network drivers in lib/. It needs the package pkg
# (tools/pkg_stage_pkg.sh); NEEDS_PKG: the oldest version that can install it.
set -e
cd "$(dirname "$0")/.."
STAGE=${1:-Output/ports/pkg/ports-stage/qos-system}
OUT=Output
[ "$QOS_64" = 1 ] && OUT=Output/x86_64
SIGNING_KEY=${SIGNING_KEY:-$HOME/.config/qos/signing/development.key}
NEEDS_PKG=${NEEDS_PKG:-0.1.7}
list_of() {
	sed -n "s/^$1=\"\\(.*\\)\"\$/\\1/p" tools/build_lib.sh
}
LEFT_OUT="probe $(list_of DRIVERS)"
is_left_out() {
	case " $LEFT_OUT " in *" $1 "*) return 0 ;; esac
	return 1
}
# stage DIRECTORY NAME...: the built files as system/DIRECTORY/NAME
stage() {
	directory=$STAGE/system/$1
	shift
	mkdir -p "$directory"
	for name in "$@"; do
		is_left_out "$name" && continue
		[ -f "$OUT/$name.prt" ] || { echo "pkg_stage_system: $OUT/$name.prt isn't built" >&2; exit 1; }
		cp "$OUT/$name.prt" "$directory/$name"
	done
	# one no longer in the list leaves the package
	for file in "$directory"/*; do
		name=$(basename "$file")
		case " $* " in *" $name "*) is_left_out "$name" || continue ;; esac
		rm "$file"
	done
}
MODULES=$(list_of MODULES)
[ -n "$MODULES" ] || { echo "pkg_stage_system: no MODULES in tools/build_lib.sh" >&2; exit 1; }
# shellcheck disable=SC2086
stage mods $MODULES
mkdir -p "$STAGE/system/lib"
cp "$OUT/drivers" "$STAGE/system/lib/drivers"
cp "$OUT/bce.fw" "$STAGE/system/lib/bce.fw"
for name in $(list_of NETWORK_DRIVERS); do	# kept there, enabled in mods/ by sbin/netmod
	cp "$OUT/$name.prt" "$STAGE/system/lib/net-$name"
done
cp "$OUT/qkernel.prt" "$STAGE/system/QKernel"
Output/qossign/qossign sign "$SIGNING_KEY" "$STAGE/system/QKernel" > /dev/null
cat > "$STAGE/pkginfo.json" <<EOF
{"summary": "QOS itself: QKernel and the modules",
 "description": "Replaces the machine's own, through sbin/update; restart afterwards (sudo reboot): QKernel and the modules are used from the next boot. It can be upgraded, not removed. Not in it: probe, and the drivers (the packages driver-*). The programs are the packages qos-sbin, qos-bin and pkg.",
 "category": "system",
 "needs": [{"package": "pkg", "at_least": "$NEEDS_PKG"}]}
EOF
echo "pkg_stage_system: QKernel, $(ls "$STAGE/system/mods" | wc -l) modules in $STAGE/system"
