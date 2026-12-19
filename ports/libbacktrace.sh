# libbacktrace (GCC 16.2.0's): reads a program's own DWARF debug
# information to turn code addresses into function, file and line, and
# walks the stack (backtrace_full). For the port cpptrace, which uses it to
# name the frames of a trace. Static, libbacktrace.a and backtrace.h in the
# sysroot.
#
# From the same archive as the port libstdcxx (already there if that one
# was built). Its configure insists on linking test programs, so the
# sources are compiled here directly, with the configuration written out:
# ELF 32, files read with read() into malloc'd memory (read.c, alloc.c: no
# mmap on QOS), the program's file named by the caller (cpptrace: the
# runtime's program_name()), no readlink, shared libraries through
# dl_iterate_phdr (only the program is reported,
# Src/user/runtime/dl_iterate_phdr.cpp), no threads, no
# compressed debug sections. backtrace.h is installed with <stdint.h> for
# gstdint.h, which a GCC build generates.
PORT_VERSION=16.2.0
PORT_URL=https://ftp.gnu.org/gnu/gcc/gcc-16.2.0/gcc-16.2.0.tar.xz
PORT_SHA256=e6738e29597f733270731aa90600f37ffdc045079dfc27ec7e8192cc81085c3e
PORT_SOURCE=gcc-16.2.0

LIBBACKTRACE_SOURCES="atomic dwarf fileline posix print sort state backtrace simple elf read alloc"

port_build_custom() {
	source="$PORT_SOURCE_DIR/libbacktrace"
	cat > config.h <<'EOF'
#define BACKTRACE_ELF_SIZE 32
#define HAVE_ATOMIC_FUNCTIONS 1
#define HAVE_SYNC_FUNCTIONS 1
#define HAVE_CLOCK_GETTIME 1
#define HAVE_DECL_STRNLEN 1
#define HAVE_DECL_GETPAGESIZE 0
#define HAVE_DECL__PGMPTR 0
#define HAVE_DL_ITERATE_PHDR 1
#define HAVE_LINK_H 1
#define HAVE_GETIPINFO 1
#define HAVE_INTTYPES_H 1
#define HAVE_STDINT_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRING_H 1
#define HAVE_STRINGS_H 1
#define HAVE_SYS_STAT_H 1
#define HAVE_SYS_TYPES_H 1
#define HAVE_UNISTD_H 1
#define STDC_HEADERS 1
#define SIZEOF_CHAR 1
#define SIZEOF_SHORT 2
#define SIZEOF_INT 4
#define SIZEOF_LONG 4
#define SIZEOF_VOID_P 4
EOF
	if [ "$QOS_ARCH" = x86_64 ]; then	# (the 64-bit image's: 8-byte longs and pointers, ELF64 files)
		sed -i 's/^#define SIZEOF_LONG 4$/#define SIZEOF_LONG 8/; s/^#define SIZEOF_VOID_P 4$/#define SIZEOF_VOID_P 8/; s/^#define BACKTRACE_ELF_SIZE 32$/#define BACKTRACE_ELF_SIZE 64/' config.h
	fi
	sed -e 's/@BACKTRACE_SUPPORTED@/1/' -e 's/@BACKTRACE_USES_MALLOC@/1/' \
		-e 's/@BACKTRACE_SUPPORTS_THREADS@/0/' -e 's/@BACKTRACE_SUPPORTS_DATA@/1/' \
		"$source/backtrace-supported.h.in" > backtrace-supported.h
	objects=""
	for name in $LIBBACKTRACE_SOURCES; do
		"$QOS_GCC" $QOS_WIDTH_FLAGS -Os -fno-pic -fstack-protector-strong -mstack-protector-guard=global \
			-fcf-protection=none -ffunction-sections -fdata-sections -funwind-tables --sysroot="$QOS_SYSROOT" \
			-I. -I"$source" -I"$PORT_SOURCE_DIR/include" \
			-I"$QOS_ROOT/Src/user/runtime/include" -I"$QOS_ROOT/Src/user/compat/posix/include" \
			-I"$QOS_ROOT/Src/user/compat/picolibc/include" -I"$QOS_ROOT/Src/user/compat/gnu/include" \
			-c "$source/$name.c" -o "$name.o" || return 1
		objects="$objects $name.o"
	done
	rm -f libbacktrace.a
	# shellcheck disable=SC2086
	ar rcs libbacktrace.a $objects \
		&& mkdir -p "$PORT_PREFIX/lib" "$PORT_PREFIX/include" \
		&& cp libbacktrace.a "$PORT_PREFIX/lib/" \
		&& sed 's/#include "gstdint.h"/#include <stdint.h>/' "$source/backtrace.h" > "$PORT_PREFIX/include/backtrace.h" \
		&& cp backtrace-supported.h "$PORT_PREFIX/include/"
}
