#!/bin/sh
# Stages the package qos-sbin (Docs/Packages.md, "System files"): the
# programs of sbin/ (build_lib.sh's DAEMON_PROGRAMS) as system files,
# installed through sbin/update. Apart from qos-system, since they may need
# exports of its modules: pkg installs them once those run.
# Then publish it: tools/pkg_publish.py qos-sbin VERSION DIR ...
#   QOS_64=1 tools/pkg_stage_sbin.sh [DIR]   (default Output/ports/pkg/ports-stage/qos-sbin)
#
# Never in it, since a machine may be without them on purpose: probed (raw
# access over the network, not on a release image), nettermd (a terminal
# without a login, not on an installed one). Nor pkg and update: the
# package pkg (tools/pkg_stage_pkg.sh).
set -e
cd "$(dirname "$0")/.."
STAGE=${1:-Output/ports/pkg/ports-stage/qos-sbin}
OUT=Output
[ "$QOS_64" = 1 ] && OUT=Output/x86_64
LEFT_OUT="probed nettermd pkg update netmod"
DAEMONS=$(sed -n "s/^DAEMON_PROGRAMS=\"\\(.*\\)\"\$/\\1/p" tools/build_lib.sh)
[ -n "$DAEMONS" ] || { echo "pkg_stage_sbin: no DAEMON_PROGRAMS in tools/build_lib.sh" >&2; exit 1; }
mkdir -p "$STAGE/system/sbin"
for program in $DAEMONS; do
	case " $LEFT_OUT " in *" $program "*) continue ;; esac
	[ -f "$OUT/$program.prt" ] || { echo "pkg_stage_sbin: $OUT/$program.prt isn't built" >&2; exit 1; }
	cp "$OUT/$program.prt" "$STAGE/system/sbin/$program"
done
# a program no longer in the list leaves the package
for file in "$STAGE"/system/sbin/*; do
	program=$(basename "$file")
	case " $DAEMONS " in *" $program "*) case " $LEFT_OUT " in *" $program "*) ;; *) continue ;; esac ;; esac
	rm "$file"
done
cat > "$STAGE/pkginfo.json" <<'EOF'
{"summary": "QOS's own programs of sbin/ (sshd, sudo, mount, reboot, ...)",
 "description": "Replaces the machine's own, through sbin/update; daemons that run go on as they are until the next boot. It can be upgraded, not removed. When it needs a newer qos-system: that first, then a restart. Not in it: probed and nettermd; pkg and update are the package pkg.",
 "category": "system"}
EOF
echo "pkg_stage_sbin: $(ls "$STAGE/system/sbin" | wc -l) programs in $STAGE/system/sbin"
