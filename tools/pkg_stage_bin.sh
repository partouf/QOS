#!/bin/sh
# Stages the package qos-bin (Docs/Packages.md, "System files"): QOS's own
# programs of bin/ as system files (system/bin/NAME), installed over the
# image's through sbin/update. The programs are build_lib.sh's PROGRAMS
# that go to bin/: not DAEMON_PROGRAMS (sbin/), not linux (a package of
# its own). Built ones from Output/x86_64 (QOS_64=1) or Output, as signed by
# the build. Then publish it: tools/pkg_publish.py qos-bin VERSION DIR ...
#   tools/pkg_stage_bin.sh [DIR]   (default Output/ports/pkg/ports-stage/qos-bin)
set -e
cd "$(dirname "$0")/.."
STAGE=${1:-Output/ports/pkg/ports-stage/qos-bin}
OUT=Output
[ "$QOS_64" = 1 ] && OUT=Output/x86_64
list_of() {
	sed -n "s/^$1=\"\\(.*\\)\"\$/\\1/p" tools/build_lib.sh
}
PROGRAMS=$(list_of PROGRAMS)
DAEMONS=$(list_of DAEMON_PROGRAMS)
[ -n "$PROGRAMS" ] && [ -n "$DAEMONS" ] || { echo "pkg_stage_bin: no PROGRAMS or DAEMON_PROGRAMS in tools/build_lib.sh" >&2; exit 1; }
mkdir -p "$STAGE/system/bin"
for program in $PROGRAMS; do
	case " $DAEMONS linux " in *" $program "*) continue ;; esac
	[ -f "$OUT/$program.prt" ] || { echo "pkg_stage_bin: $OUT/$program.prt isn't built" >&2; exit 1; }
	cp "$OUT/$program.prt" "$STAGE/system/bin/$program"
done
# a program no longer in the list leaves the package
for file in "$STAGE"/system/bin/*; do
	program=$(basename "$file")
	case " $PROGRAMS " in *" $program "*) case " $DAEMONS linux " in *" $program "*) ;; *) continue ;; esac ;; esac
	rm "$file"
done
cat > "$STAGE/pkginfo.json" <<'EOF'
{"summary": "QOS's own programs of bin/ (ls, cat, sh, ...)",
 "description": "Replaces the image's bin/ programs, through sbin/update; it can be upgraded afterwards, not removed. bin/linux is the package linux.",
 "category": "system",
 "needs": [{"export": "pkg:removes_dropped_files"}]}
EOF
echo "pkg_stage_bin: $(ls "$STAGE/system/bin" | wc -l) programs in $STAGE/system/bin"
