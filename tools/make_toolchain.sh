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
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUTPUT=${QOS_OUTPUT:-$ROOT/Output}
GCC_ROOT=${QOS_GCC_ROOT:-/opt/compiler-explorer/gcc-16.2.0}
GXX=${CXX:-$GCC_ROOT/bin/g++}
GCC=${GXX%g++}gcc
TOOLCHAIN=$OUTPUT/toolchain
mkdir -p "$TOOLCHAIN/bin"
LIBGCC=$("$GCC" -m32 -print-libgcc-file-name)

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
# QOS programs (32-bit, ring 3) with gcc: made by tools/make_toolchain.sh

*self_spec:
+ %{!m32:-m32} -march=i686 -mtune=i686 -mpreferred-stack-boundary=2 %{!masm=*:-masm=intel} -fno-builtin -fno-asynchronous-unwind-tables %{!fpic:%{!fPIC:%{!shared:-fno-pic}}} %{shared:-fPIC} -fno-stack-protector -fcf-protection=none -fno-ident --param=min-pagesize=0 -ffunction-sections -fdata-sections %{!fno-lto:-flto=auto -ffat-lto-objects} %{!shared:-no-pie} %{!-sysroot=*:--sysroot=$OUTPUT/picolibc} -L$OUTPUT

*cpp:
+ -U__linux -U__linux__ -U__gnu_linux__ -Ulinux -U__unix -U__unix__ -Uunix -D__QOS__=1 -isystem $ROOT/Src/user/include -isystem $ROOT/third_party/libstdc++ -isystem $ROOT/Src/cpp/include -isystem $ROOT/third_party/fmt/include

*cc1plus:
+ %{!fexceptions:-fno-exceptions} %{!frtti:-fno-rtti} -fno-threadsafe-statics %{!std=*:-std=c++26}

*link:
-m elf_i386 --build-id=none --hash-style=sysv -z now --eh-frame-hdr %{shared:-shared -z relro -z separate-code -z noexecstack;:-T $ROOT/Src/user/user.ld --gc-sections --no-dynamic-linker -u _start} -rpath-link $OUTPUT/imports -L$TOOLCHAIN/lib -L$OUTPUT/picolibc/usr/lib --as-needed

*startfile:


*endfile:


*lib:
%{!shared:-lc}

*libgcc:
$LIBGCC

*link_gcc_c_sequence:
%L %G

*link_libgcc:


EOF

# The C library of programs, as gcc links it (-lc): like glibc's libc.so,
# a linker script naming the parts, as a group (they use each other): the
# runtime (crt0 with _start, operator new, streams), libposix (the POSIX
# calls under picolibc), picolibc, and the modules that the runtime itself
# calls (channels: the terminal; fs: files), only if the program uses them.
# Other modules, those libposix uses included (netsockets for the sockets,
# randomness for getentropy and /dev/urandom), are named by the programs
# that use them (-lnetsockets). Found ahead of picolibc's own libc.a
# (-L$TOOLCHAIN/lib first), outside the sysroot, so ld takes its paths as
# they are.
mkdir -p "$TOOLCHAIN/lib"
write_if_changed "$TOOLCHAIN/lib/libc.so" <<EOF
/* QOS's C library for programs: made by tools/make_toolchain.sh */
GROUP ( $OUTPUT/libqosrt.a $OUTPUT/libposix.a $OUTPUT/picolibc/usr/lib/libc.a
	AS_NEEDED ( $OUTPUT/libchannels.so $OUTPUT/libfs.so ) )
EOF

for driver in gcc g++; do
	if [ $driver = gcc ]; then compiler=$GCC; else compiler=$GXX; fi
	write_if_changed "$TOOLCHAIN/bin/i686-qos-$driver" <<EOF
#!/bin/sh
# QOS's compiler (tools/make_toolchain.sh): $driver with qos.specs
exec "$ROOT/tools/qos-driver.sh" "$compiler" "$TOOLCHAIN/qos.specs" "$OUTPUT" "\$@"
EOF
	chmod +x "$TOOLCHAIN/bin/i686-qos-$driver"
done
