# cpptrace (https://github.com/jeremy-rifkin/cpptrace): stack traces for
# C++ programs, with function names, files and lines:
# cpptrace::generate_trace().print(), cpptrace::stacktrace::current(),
# and exceptions that carry the trace of where they were thrown
# (cpptrace::logic_error, cpptrace::runtime_error, ...). Static,
# libcpptrace.a and its headers. Needs the ports libstdcxx (exceptions)
# and libbacktrace first.
#
# Built for QOS as for Linux (-D__linux: QOS's compiler doesn't predefine
# it, and cpptrace knows no other ELF system): the stack is walked
# with libgcc's _Unwind_Backtrace (the port libstdcxx's libgcc_eh.a), names
# are demangled with __cxa_demangle, and functions, files and lines come
# from libbacktrace, which reads the program's DWARF debug information
# from its file, which it finds as on Linux: readlink("/proc/self/exe")
# (libposix mounts the module fs's program layer at proc, Docs/FsLayers.md).
# With
# exceptions and RTTI (it throws and uses typeid); its std::mutex is a
# no-op (ports/cpptrace/include/mutex: programs are single-threaded).
#
# A program using it: compiled with -fexceptions, -frtti (as cpptrace is:
# its exception classes' vtables must agree) and -g (no debug
# information: addresses and no names), linked with cpptrace and
# backtrace (target_link_libraries(NAME PRIVATE cpptrace backtrace)).
# Not available: CPPTRACE_TRY/CPPTRACE_CATCH (the trace of any exception
# at its catch: it patches code at run time through /proc/self/maps and
# mprotect, which QOS doesn't have; a program using them doesn't link),
# traces on a crash (no signals), shared libraries' frames (dl_iterate_phdr
# reports only the program).
PORT_VERSION=1.0.4
PORT_URL=https://github.com/jeremy-rifkin/cpptrace/archive/refs/tags/v1.0.4.tar.gz
PORT_SHA256=5c9f5b301e903714a4d01f1057b9543fa540f7bfcc5e3f8bd1748e652e24f9ea
PORT_SOURCE=cpptrace-1.0.4

port_build_custom() {
	"${CMAKE:-cmake}" -S "$PORT_SOURCE_DIR" -B . -G Ninja -DCMAKE_TOOLCHAIN_FILE="$QOS_ROOT/cmake/qos-toolchain.cmake" \
		-DCMAKE_BUILD_TYPE=Release \
		-DCMAKE_INSTALL_PREFIX="$PORT_PREFIX" \
		-DCMAKE_CXX_FLAGS_RELEASE="-DNDEBUG -D__linux -fexceptions -frtti -isystem $QOS_ROOT/ports/cpptrace/include" \
		-DBUILD_SHARED_LIBS=OFF -DCPPTRACE_POSITION_INDEPENDENT_CODE=OFF -DCPPTRACE_DISABLE_CXX_20_MODULES=ON \
		-DCPPTRACE_UNWIND_WITH_UNWIND=ON -DCPPTRACE_GET_SYMBOLS_WITH_LIBBACKTRACE=ON \
		-DCPPTRACE_DEMANGLE_WITH_CXXABI=ON \
		&& "${CMAKE:-cmake}" --build . && "${CMAKE:-cmake}" --install .
}
