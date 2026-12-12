# libstdc++ (GCC 16.2.0's, libstdc++-v3): the compiled part of the C++
# standard library for programs, as static libraries in the sysroot:
# std::map's and std::set's tree functions, streams and locales
# (std::stringstream), std::make_shared's pieces, ... Programs keep using
# gcc's own headers, adjusted for picolibc (Src/user/runtime/include and Src/user/compat,
# third_party/libstdc++); this is built for the same configuration: a
# newlib-like C library, the generic locale, no threads, static. Only the
# libraries are installed, three of them:
#
#   libstdc++.a     with the flags of programs (-fno-exceptions -fno-rtti);
#                   needed by the port ftxui (Docs/Ui.md)
#   libstdc++_eh.a  the same with exceptions and RTTI, for programs that
#                   use exceptions (qos_exceptions() in
#                   cmake/qos-toolchain.cmake): throw, catch,
#                   std::bad_alloc, std::out_of_range, ..., and
#                   std::terminate's message for an uncaught one
#   libgcc_eh.a     GCC's unwinder (libgcc's unwind-dw2*.c), which a throw
#                   walks the stack with; it finds the unwind tables
#                   (.eh_frame_hdr) through dl_iterate_phdr
#                   (Src/user/runtime/dl_iterate_phdr.cpp). The compiler's
#                   own libgcc_eh.a is built for glibc (threads, TLS,
#                   _dl_find_object).
#
# --with-target-subdir: as when built inside a GCC tree, which skips the
# link tests a newlib build doesn't allow (libbacktrace's fcntl,
# getexecname, ...), taking known answers. The thread model is "single",
# as QOS's headers have it (Src/user/runtime/include/bits/gthr-default.h): the
# compiler would say "posix", for the Linux it was built for.
PORT_VERSION=16.2.0
PORT_URL=https://ftp.gnu.org/gnu/gcc/gcc-16.2.0/gcc-16.2.0.tar.xz
PORT_SHA256=e6738e29597f733270731aa90600f37ffdc045079dfc27ec7e8192cc81085c3e
PORT_SOURCE=gcc-16.2.0

# What QOS's runtime has itself (Src/user/runtime), taken out of the
# libraries so the two never collide. Out of both: std::filesystem
# (filesystem.cpp: QOS's own, over the module fs). Out of libstdc++.a only:
# operator new and delete and std::nothrow (new.cpp: a failed new ends the
# program with "out of memory"; std::set_new_handler goes with them) and
# the std::__throw_* functions (throw.cpp: each says what went wrong, then
# ends the program); libstdc++_eh.a keeps its own, which throw. The
# runtime's versions are weak, so where both are linked (members that hold
# more than one function: system_error.o, future.o, ...), libstdc++'s take
# over.
QOS_FILESYSTEM_MEMBERS="fs_dir.o fs_ops.o fs_path.o cow-fs_dir.o cow-fs_ops.o cow-fs_path.o"
QOS_OWN_MEMBERS="new_op.o new_opa.o new_opant.o new_opnt.o new_opv.o new_opva.o new_opvant.o new_opvnt.o \
del_op.o del_opa.o del_opant.o del_opnt.o del_ops.o del_opsa.o del_opv.o del_opva.o del_opvant.o del_opvnt.o \
del_opvs.o del_opvsa.o new_handler.o functexcept.o $QOS_FILESYSTEM_MEMBERS"

PROGRAM_FLAGS="-m32 -march=i686 -Os -mpreferred-stack-boundary=2 -fno-asynchronous-unwind-tables -fno-pic \
-fstack-protector-strong -mstack-protector-guard=global -fcf-protection=none -ffunction-sections -fdata-sections"

# configure_libstdcxx FLAGS OPTION...: configure libstdc++ in the current
# directory, for QOS, compiled with FLAGS
configure_libstdcxx() {
	flags="$1 --sysroot=$QOS_SYSROOT"; shift
	"$PORT_SOURCE_DIR/libstdc++-v3/configure" --host=i686-pc-elf --build=x86_64-pc-linux-gnu \
		--prefix="$PORT_BUILD_DIR/install" --disable-shared --enable-static --disable-multilib --with-newlib \
		--disable-libstdcxx-pch --disable-threads --disable-nls \
		--enable-clocale=generic --disable-libstdcxx-backtrace \
		--with-target-subdir=i686-pc-elf gcc_cv_target_thread_file=single \
		CC="$QOS_GCC" CXX="${QOS_GCC%gcc}g++" CFLAGS="$flags" CXXFLAGS="$flags" "$@"
}

# build_unwinder: libgcc_eh.a from libgcc's sources, without a GCC build
# tree: the headers GCC's configure would generate are written here
# (little is needed: no target hooks, no threads), <link.h> and <elf.h>
# are QOS's (Src/user/compat/gnu/include). Exceptions are found through PT_GNU_EH_FRAME
# (dl_iterate_phdr), not by registering each object's tables at start.
build_unwinder() {
	mkdir -p unwind/config && cd unwind || return 1
	echo '#define USED_FOR_TARGET' > config/tconfig.h
	echo '#define DWARF_REG_TO_UNWIND_COLUMN(REGNO) (REGNO)' > config/tm.h
	: > config/libgcc_tm.h; : > config/auto-target.h
	rm -f config/elf.h	# once an empty stand-in; <elf.h> is QOS's now (Src/user/compat/gnu/include), which <link.h> needs
	echo '#include "no-unwind.h"' > config/md-unwind-def.h
	echo '#include "no-unwind.h"' > config/md-unwind-support.h
	echo '#include "gthr-single.h"' > config/gthr-default.h
	cp "$PORT_SOURCE_DIR/libgcc/unwind-generic.h" config/unwind.h
	for source in unwind-dw2 unwind-dw2-fde-dip unwind-c; do
		"$QOS_GCC" $PROGRAM_FLAGS -fexceptions --sysroot="$QOS_SYSROOT" -fbuilding-libgcc -DIN_GCC -DIN_LIBGCC2 \
			-DUSE_PT_GNU_EH_FRAME -Iconfig -I"$QOS_ROOT/Src/user/runtime/include" -I"$QOS_ROOT/Src/user/compat/posix/include" \
			-I"$QOS_ROOT/Src/user/compat/picolibc/include" -I"$QOS_ROOT/Src/user/compat/gnu/include" \
			-I"$PORT_SOURCE_DIR/libgcc" \
			-I"$PORT_SOURCE_DIR/libgcc/config" -I"$PORT_SOURCE_DIR/gcc" -I"$PORT_SOURCE_DIR/include" \
			-c "$PORT_SOURCE_DIR/libgcc/$source.c" -o $source.o || return 1
	done
	rm -f libgcc_eh.a && ar rcs libgcc_eh.a unwind-dw2.o unwind-dw2-fde-dip.o unwind-c.o \
		&& cp libgcc_eh.a "$PORT_PREFIX/lib/" && cd ..
}

port_build_custom() {
	# make doesn't see changed flags: configured and compiled anew then
	if [ "$(cat flags 2> /dev/null)" != "$PROGRAM_FLAGS" ]; then
		rm -rf plain exceptions unwind
		printf '%s' "$PROGRAM_FLAGS" > flags
	fi
	mkdir -p "$PORT_PREFIX/lib" plain exceptions \
		&& ( cd plain && configure_libstdcxx "$PROGRAM_FLAGS -fno-exceptions -fno-rtti" --disable-libstdcxx-verbose \
			&& make -j"$JOBS" && cp src/.libs/libstdc++.a "$PORT_PREFIX/lib/" \
			&& ar d "$PORT_PREFIX/lib/libstdc++.a" $QOS_OWN_MEMBERS ) \
		&& ( cd exceptions && configure_libstdcxx "$PROGRAM_FLAGS -fexceptions" \
			--enable-libstdcxx-static-eh-pool --with-libstdcxx-eh-pool-obj-count=4 \
			&& make -j"$JOBS" && cp src/.libs/libstdc++.a "$PORT_PREFIX/lib/libstdc++_eh.a" \
			&& ar d "$PORT_PREFIX/lib/libstdc++_eh.a" $QOS_FILESYSTEM_MEMBERS ) \
		&& build_unwinder
}
