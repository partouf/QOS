#!/bin/sh
# Stages the package pkg (Docs/Packages.md, "System files"): sbin/pkg and
# sbin/update from the build, apart from qos-system, so that a machine can
# get a newer pkg before the packages that need it.
# fs::replace_kernel, which update calls, isn't among its needs: only clearance 1
# may call it, and a pkg from before 2026-12-29 takes such an export for missing.
# Then publish it: tools/pkg_publish.py pkg VERSION DIR ...
#   QOS_64=1 tools/pkg_stage_pkg.sh [DIR]   (default Output/ports/pkg/ports-stage/pkg)
set -e
cd "$(dirname "$0")/.."
STAGE=${1:-Output/ports/pkg/ports-stage/pkg}
OUT=Output
[ "$QOS_64" = 1 ] && OUT=Output/x86_64
mkdir -p "$STAGE/system/sbin"
for program in pkg update; do
	[ -f "$OUT/$program.prt" ] || { echo "pkg_stage_pkg: $OUT/$program.prt isn't built" >&2; exit 1; }
	cp "$OUT/$program.prt" "$STAGE/system/sbin/$program"
done
cat > "$STAGE/pkginfo.json" <<'EOF'
{"summary": "The package manager: sbin/pkg, and sbin/update, which installs system files",
 "description": "Replaces the machine's own, through sbin/update; the new update daemon runs from the next boot. It can be upgraded, not removed.",
 "category": "system",
 "without_needs": ["export:_ZN2fs14replace_kernelESt4spanIKcLm18446744073709551615EE"]}
EOF
echo "pkg_stage_pkg: pkg and update in $STAGE/system/sbin"
