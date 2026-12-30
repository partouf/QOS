#!/bin/sh
# Makes the QOS toolchain in Output/toolchain: i686-qos-gcc and
# i686-qos-g++, the build machine's gcc made into a compiler for QOS
# programs by a specs file (qos.specs) and tools/qos-driver.sh, so that a
# plain
#
#   Output/toolchain/bin/i686-qos-g++ -Os hello.cpp -o hello
#
# builds a QOS program: QOS's code flags (why each one: tools/cxxflags.sh),
# headers and sysroot (picolibc), the programs' linker script and QOS's
# start code and libraries; __QOS__ defined and the build machine's Linux
# macros not. QOS's own programs, its libraries for programs and the CMake
# toolchain (cmake/qos-toolchain.cmake) are built with it. The paths are
# this tree's (QOS_OUTPUT for another Output/): run it again when the tree
# moves; tools/build_lib.sh runs it before building programs. The
# libraries come from a QOS build (./compile.sh, or ./build.sh programs).
# The compiler: CXX (gcc next to it), else QOS_GCC_ROOT's. A file is only
# written when it changes, so its time says when the toolchain last did.
# QOS_ARCH=x86_64 makes x86_64-qos-gcc and x86_64-qos-g++ instead, for the
# 64-bit image's programs (Docs/LongMode.md; its QOS_OUTPUT is
# Output/x86_64): 64-bit code, the ABI's own stack alignment.
# QOS_CPU_FLAGS (-march=... -mtune=...) instead of the width's own: code
# for one processor (QOS_CPU in tools/build_lib.sh).
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUTPUT=${QOS_OUTPUT:-$ROOT/Output}
GCC_ROOT=${QOS_GCC_ROOT:-/opt/compiler-explorer/gcc-16.2.0}
GXX=${CXX:-$GCC_ROOT/bin/g++}
GCC=${GXX%g++}gcc
TOOLCHAIN=$OUTPUT/toolchain
mkdir -p "$TOOLCHAIN/bin"
QOS_ARCH=${QOS_ARCH:-i686}
if [ "$QOS_ARCH" = x86_64 ]; then
	WIDTH=-m64
	WIDTH_FLAGS="%{!m64:-m64} ${QOS_CPU_FLAGS:--march=x86-64 -mtune=generic}"
	EMULATION=elf_x86_64
	BITS=64
else
	WIDTH=-m32
	WIDTH_FLAGS="%{!m32:-m32} ${QOS_CPU_FLAGS:--march=i686 -mtune=i686} -mpreferred-stack-boundary=2"
	EMULATION=elf_i386
	BITS=32
fi
LIBGCC=$("$GCC" $WIDTH -print-libgcc-file-name)

# write_if_changed FILE: stdin into FILE, unless it holds that already
write_if_changed() {
	cat > "$1.new"
	if cmp -s "$1.new" "$1"; then
		rm "$1.new"
	else
		mv "$1.new" "$1"
	fi
}

# Spec strings: %{X:A} adds A if option X was given, %{!X:A} if not, so
# what a command line says wins (-fexceptions, -frtti, -std=...). No
# optimisation level: gcc's default (-O0) unless the command line gives one.
#   self_spec  options added to every command line, as if typed
#   cpp        preprocessor options (C and C++): the target's macros
#   cc1plus    C++ only
#   link, startfile, lib, libgcc, endfile: the link (gcc's own for
#              Linux replaced: no crt1.o, glibc, dynamic linker)
write_if_changed "$TOOLCHAIN/qos.specs" <<EOF
# QOS programs ($BITS-bit, ring 3) with gcc: made by tools/make_toolchain.sh

*self_spec:
+ $WIDTH_FLAGS %{!masm=*:-masm=intel} -fno-builtin -fno-asynchronous-unwind-tables %{!fpic:%{!fPIC:%{!shared:-fno-pic}}} %{shared:-fPIC} -fstack-protector-strong -mstack-protector-guard=global -fcf-protection=none -fno-ident --param=min-pagesize=0 -ffunction-sections -fdata-sections %{!fno-lto:-flto=auto -ffat-lto-objects} %{!shared:-no-pie} %{!-sysroot=*:--sysroot=$OUTPUT/picolibc} -L$OUTPUT

*cpp:
+ -U__linux -U__linux__ -U__gnu_linux__ -Ulinux -U__unix -U__unix__ -Uunix -D__QOS__=1 -isystem $ROOT/Src/user/runtime/include -isystem $ROOT/Src/user/compat/posix/include -isystem $ROOT/Src/user/compat/picolibc/include -isystem $ROOT/Src/user/compat/gnu/include -isystem $ROOT/third_party/libstdc++ -isystem $ROOT/Src/cpp/include -isystem $ROOT/third_party/fmt/include

*cc1plus:
+ %{!fexceptions:-fno-exceptions} %{!frtti:-fno-rtti} -fno-threadsafe-statics %{!std=*:-std=c++26}

*link:
-m $EMULATION --build-id=none --hash-style=sysv -z now --eh-frame-hdr %{shared:-shared -z relro -z separate-code -z noexecstack;:-T $ROOT/Src/user/user.ld --gc-sections --no-dynamic-linker -u _start} -rpath-link $OUTPUT/imports -L$TOOLCHAIN/lib -L$OUTPUT/picolibc/usr/lib --as-needed

*startfile:


*endfile:


*lib:
%{pthread:-lpthread} %{!shared:-lc} %{shared:-lssp_nonshared}

*libgcc:
$LIBGCC

*link_gcc_c_sequence:
%L %G

*link_libgcc:


EOF

# The C library of programs, as gcc links it (-lc): like glibc's libc.so,
# a linker script naming the parts, as a group (they use each other): the
# runtime (crt0 with _start, operator new, streams), libposix (the POSIX
# calls under picolibc), picolibc, and the modules that the runtime and
# libposix call (AS_NEEDED below), only if the program uses them. Other modules are named by the programs that use
# them (-lprobe). Found ahead of picolibc's own libc.a
# (-L$TOOLCHAIN/lib first), outside the sysroot, so ld takes its paths as
# they are.
mkdir -p "$TOOLCHAIN/lib"
# Next to it, the import libraries of the modules libposix uses beyond
# those: Zig's link for QOS names them with -lc (Docs/Zig.md), and lld
# looks for its libc's libraries only here
for module in netsockets randomness threads; do
	ln -sf "$OUTPUT/lib$module.so" "$TOOLCHAIN/lib/lib$module.so"
done
# libpthread (POSIX threads, -lpthread, -pthread) is a library of its own,
# not in the group: only programs that start threads link it.
# libssp_nonshared.a, ahead of picolibc: __stack_chk_fail_local for -fPIC
# code linked into a program (OpenSSL's static libraries), which would
# otherwise pull picolibc's ssp object and its second __stack_chk_guard
ln -sf "$OUTPUT/libpthread.a" "$TOOLCHAIN/lib/libpthread.a"
write_if_changed "$TOOLCHAIN/lib/libc.so" <<EOF
/* QOS's C library for programs: made by tools/make_toolchain.sh */
GROUP ( $OUTPUT/libqosrt.a $OUTPUT/libposix.a $OUTPUT/libssp_nonshared.a $OUTPUT/picolibc/usr/lib/libc.a
	AS_NEEDED ( $OUTPUT/libchannels.so $OUTPUT/libfs.so $OUTPUT/libuserenv.so $OUTPUT/libthreads.so
		$OUTPUT/libnetsockets.so $OUTPUT/librandomness.so $OUTPUT/libnetdev.so $OUTPUT/libnetstack.so
		$OUTPUT/libmemory.so $OUTPUT/libprograms.so ) )
EOF

for driver in gcc g++; do
	if [ $driver = gcc ]; then compiler=$GCC; else compiler=$GXX; fi
	write_if_changed "$TOOLCHAIN/bin/$QOS_ARCH-qos-$driver" <<EOF
#!/bin/sh
# QOS's compiler (tools/make_toolchain.sh): $driver with qos.specs
exec "$ROOT/tools/qos-driver.sh" "$compiler" "-specs=$TOOLCHAIN/qos.specs" "$OUTPUT" "\$@"
EOF
	chmod +x "$TOOLCHAIN/bin/$QOS_ARCH-qos-$driver"
done

# Clang with LLVM's QOS target (i686-pc-qos, x86_64-pc-qos), if
# QOS_CLANG_DIR names the directory of a clang that has it:
# QOS_ARCH-pc-qos-clang and -clang++ here run it with the target and the
# config files next to them (QOS_ARCH-pc-qos-clang.cfg, -clang++.cfg: what
# the specs give gcc), given explicitly (clang would look next to its own
# binary, following links).
# The target's driver brings the link (-m for the width, user.ld from the
# sysroot's usr/lib, -lpthread for -pthread, -lc, -lssp_nonshared for
# shared libraries, -lgcc from a -L directory) and the target's defaults
# (no PIC/PIE, the stack protector with the global canary, __QOS__,
# _GNU_SOURCE for C++ as g++ has it; i686: a 4-byte stack and emulated
# TLS; x86_64: native TLS through FS). No LTO: clang
# can't read gcc's LTO objects (the libraries' fat objects link through
# their code); -fPIC for shared libraries is the caller's.
GXX_INCLUDE=$GCC_ROOT/include/c++/$("$GCC" -dumpversion)
if [ "$QOS_ARCH" = x86_64 ]; then
	CLANG_TARGET=x86_64-pc-qos
	GXX_TARGET_INCLUDE=x86_64-linux-gnu
else
	CLANG_TARGET=i686-pc-qos
	GXX_TARGET_INCLUDE=x86_64-linux-gnu/32
fi
if [ -n "$QOS_CLANG_DIR" ]; then
	ln -sf "$ROOT/Src/user/user.ld" "$OUTPUT/picolibc/usr/lib/user.ld"
	ln -sf "$LIBGCC" "$TOOLCHAIN/lib/libgcc.a"
	for driver in clang clang++; do
		rm -f "$TOOLCHAIN/bin/$CLANG_TARGET-$driver"	# was a link: clang follows it and looks for configs there
		write_if_changed "$TOOLCHAIN/bin/$CLANG_TARGET-$driver" <<EOF
#!/bin/sh
# QOS's compiler (tools/make_toolchain.sh): $driver with LLVM's QOS target
exec "$ROOT/tools/qos-driver.sh" "$QOS_CLANG_DIR/$driver" \\
	"--target=$CLANG_TARGET --no-default-config --config=$TOOLCHAIN/bin/$CLANG_TARGET-$driver.cfg" "$OUTPUT" "\$@"
EOF
		chmod +x "$TOOLCHAIN/bin/$CLANG_TARGET-$driver"
	done
	write_if_changed "$TOOLCHAIN/bin/$CLANG_TARGET-clang.cfg" <<EOF
# QOS programs with clang (tools/make_toolchain.sh): C and C++
--sysroot=$OUTPUT/picolibc
-fuse-ld=lld
-L$OUTPUT
-L$TOOLCHAIN/lib
-Wl,-rpath-link,$OUTPUT/imports
-masm=intel
-fno-builtin
-ffunction-sections
-fdata-sections
$QOS_CPU_FLAGS
-isystem $ROOT/Src/user/runtime/include
-isystem $ROOT/Src/user/compat/posix/include
-isystem $ROOT/Src/user/compat/picolibc/include
-isystem $ROOT/Src/user/compat/gnu/include
-isystem $ROOT/third_party/libstdc++
-isystem $ROOT/Src/cpp/include
-isystem $ROOT/third_party/fmt/include
EOF
	write_if_changed "$TOOLCHAIN/bin/$CLANG_TARGET-clang++.cfg" <<EOF
# QOS programs with clang++ (tools/make_toolchain.sh): C++ adds gcc's
# libstdc++ headers (after QOS's own, which adjust them) and C++'s flags
@$CLANG_TARGET-clang.cfg
-nostdinc++
-isystem $GXX_INCLUDE
-isystem $GXX_INCLUDE/$GXX_TARGET_INCLUDE
-isystem $GXX_INCLUDE/backward
-fno-exceptions
-fno-rtti
-fno-threadsafe-statics
-std=c++26
EOF
fi
