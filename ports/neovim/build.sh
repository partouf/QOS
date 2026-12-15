#!/bin/sh
# Neovim 0.13.0 for QOS, built with Neovim's own build.zig and the Zig that
# targets QOS (Docs/Zig.md, ports/zig-bootstrap-0.17.1). Steps (see
# Docs/Neovim.md): unpack the release into Output/ports/src, let Zig fetch
# its packages into zig-pkg/ (zig build -l), apply the patches here to the
# tree and to zig-pkg/<package>/, then run this. The result is
# zig-out/bin/nvim; its runtime directory goes onto the FAT32 data
# partition (/data/nvim/runtime).
#
# The libc paths file points at QOS's headers (Src/user/runtime/include and
# Src/user/compat/*/include, merged as links into one directory, since the
# file takes only one; then picolibc's) and Output/toolchain/lib (-lc). The linker script is
# passed under a name with a hash of QOS's libraries for programs: Zig's
# cache doesn't see what the -lc linker script pulls in, so this relinks
# nvim when libposix or the runtime changed.
set -e
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
ZB=$ROOT/ports/zig-bootstrap-0.17.1
WORK=$ROOT/Output/ports/neovim-build
mkdir -p "$WORK"
mkdir -p "$WORK/include"
for dir in runtime/include compat/posix/include compat/picolibc/include compat/gnu/include; do
	cp -rsf "$ROOT/Src/user/$dir/." "$WORK/include/"
done
cat > "$WORK/libc.txt" <<LIBC
include_dir=$WORK/include
sys_include_dir=$ROOT/Output/picolibc/usr/include
crt_dir=$ROOT/Output/toolchain/lib
msvc_lib_dir=
kernel32_lib_dir=
gcc_dir=
darwin_sdk_dir=
LIBC
hash=$(cat "$ROOT/Output/libposix.a" "$ROOT/Output/libpthread.a" "$ROOT/Output/libqosrt.a" "$ROOT/Output/picolibc/usr/lib/libc.a" \
	"$ROOT/Src/user/user.ld" | sha256sum | cut -c1-16)
script=$WORK/user-$hash.ld
# user.ld, and libpthread (a library of its own: not in -lc)
[ -f "$script" ] || { cat "$ROOT/Src/user/user.ld"; echo "INPUT ( $ROOT/Output/libpthread.a )"; } > "$script.part"
[ -f "$script" ] || mv "$script.part" "$script"
cd "$ROOT/Output/ports/src/neovim-0.13.0"
exec "$ZB/out/host/bin/zig" build --zig-lib="$ZB/zig/lib" nvim_bin -Dtarget=x86-qos -Dcpu=i686 -Dluajit=false \
	-Doptimize=ReleaseSmall -Dtarget-libc="$WORK/libc.txt" -Dlinker-script="$script" "$@"
