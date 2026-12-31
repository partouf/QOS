add_executable(linux linux.cpp execution.cpp children.cpp elf_file.cpp initial_stack.cpp system_calls.cpp sockets.cpp socket_streams.cpp threads.cpp translation.cpp files.cpp memory.cpp
	directories.cpp events.cpp perf_events.cpp framebuffer.cpp tracing.cpp process.cpp interruption.cpp raw_keys.cpp signatures.cpp monocypher.cpp sound.cpp virtual_consoles.cpp waiting.cpp
	${QOS_ROOT}/Src/cpp/signing/signed_file.cpp detail/file_system_kinds.cpp detail/socket_messages.cpp detail/terminal_settings.cpp)
# its own headers by their path from this folder ("detail/terminal_settings.h")
target_include_directories(linux PRIVATE "${CMAKE_CURRENT_LIST_DIR}")
# libposix's own headers, which include each other by their path from its
# folder ("descriptors.h"): files.cpp hands pipes on (files/pipes.h)
target_include_directories(linux PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../compat/posix")
# its threads are libpthread's (threads.cpp)
target_link_libraries(linux PRIVATE cpus display memory programs threads)
include(${QOS_ROOT}/cmake/OptionalModules.cmake)
qos_optional_modules(linux hdaudio perf)
if(NOT QOS_ARCH STREQUAL "x86_64")	# 64-bit: linux-libraries.ld has them (below)
	find_package(Threads REQUIRED)
	target_link_libraries(linux PRIVATE Threads::Threads)
endif()
# a POSIX program: errno allowed (Src/user/CMakeLists.txt)
set_property(TARGET linux PROPERTY QOS_POSIX ON)
# In the 64-bit image far away, at 0x7F0000000000, near the top of the
# lower half, with its heap after it (QKernel: a program above 4GB gets
# its heap there), so that the Linux program has the low addresses
# (Docs/KernelAddressSpace.md, "bin/linux's own layout"): position-
# independent code, its own and the libraries' (build_pic_libraries in
# tools/build_lib.sh: linux-libraries.ld instead of the toolchain's -lc,
# hence -nodefaultlibs, and libgcc named again, by its path)
if(QOS_ARCH STREQUAL "x86_64")
	execute_process(COMMAND ${CMAKE_CXX_COMPILER} -print-libgcc-file-name OUTPUT_VARIABLE linux_libgcc
		OUTPUT_STRIP_TRAILING_WHITESPACE)
	target_compile_options(linux PRIVATE -fPIC)
	# (-fPIC: LTO compiles at the link too; --no-relax: ld would turn GOT loads
	# into 32-bit immediates, which can't hold an address up there)
	target_link_options(linux PRIVATE -fPIC "-Wl,-Ttext-segment=0x7F0000000000" -Wl,--no-relax -nodefaultlibs)
	target_link_libraries(linux PRIVATE "${QOS_OUTPUT}/linux-libraries.ld" "${linux_libgcc}")
	set_property(TARGET linux APPEND PROPERTY LINK_DEPENDS "${QOS_OUTPUT}/linux-libraries.ld"
		"${QOS_OUTPUT}/libqosrt_pic.a" "${QOS_OUTPUT}/libposix_pic.a" "${QOS_OUTPUT}/libpthread_pic.a"
		"${QOS_OUTPUT}/picolibc-pic-build/libc.a")
endif()
