#!/bin/sh
# Stages a package driver-NAME for every driver (build_lib.sh's DRIVERS): the
# module, and what it reads. The installer leaves those out whose device a
# machine hasn't got (Docs/HardwareSupport.md); they aren't in qos-system. Not
# the network drivers: qos-system has those (NETWORK_DRIVERS).
# Then publish each: tools/pkg_publish.py driver-NAME VERSION DIR ...
#   QOS_64=1 tools/pkg_stage_drivers.sh [DIR]   (default Output/ports/pkg/ports-stage)
set -e
cd "$(dirname "$0")/.."
STAGES=${1:-Output/ports/pkg/ports-stage}
OUT=Output
[ "$QOS_64" = 1 ] && OUT=Output/x86_64
NETWORK_DRIVERS=$(sed -n 's/^NETWORK_DRIVERS="\(.*\)"$/\1/p' tools/build_lib.sh)
for name in $(sed -n 's/^DRIVERS="\(.*\)"$/\1/p' tools/build_lib.sh); do
	case " $NETWORK_DRIVERS " in *" $name "*) continue ;; esac
	stage=$STAGES/driver-$name
	mkdir -p "$stage/system/mods"
	cp "$OUT/$name.prt" "$stage/system/mods/$name"
	more=
	case $name in
	usb) more=', "needs": [{"package": "qos-system", "at_least": "0.1.24"}]' ;;
	g19) more=', "needs": [{"package": "driver-usb"}], "without_needs": ["module:usb"]' ;;
	esac
	cat > "$stage/pkginfo.json" <<EOF
{"summary": "The driver $name (the module mods/$name)",
 "description": "For a machine with its device: the command hardware says which package a device needs, hardware -m what each drives. Used from the next boot (sudo reboot).",
 "category": "drivers"$more}
EOF
done
echo "pkg_stage_drivers: in $STAGES/driver-*"
