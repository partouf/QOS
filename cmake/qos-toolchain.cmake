# CMake toolchain file for QOS user programs (32-bit, ring 3, QOS's own
# runtime): with it a plain add_executable builds a QOS program, C or C++.
#
#   cmake -S DIR -B BUILD -G Ninja -DCMAKE_TOOLCHAIN_FILE=/opt/git/qos/cmake/qos-toolchain.cmake
#
# Like a cross toolchain with its own C library: every compile gets
# picolibc and the ports (./ports.sh) as the system's headers and
# libraries (the sysroot Output/picolibc, CMAKE_SYSROOT) and
# QOS's headers (Src/user/include, libstdc++'s target headers for picolibc
# in third_party/libstdc++, the qos/ headers, {fmt}) as standard include
# directories, and every link the start code and libraries, the way gcc
# adds crt1.o and libc: the runtime (Output/libqosrt.a, crt0 with _start,
# operator new, streams), libposix (Output/libposix.a, the POSIX calls
# under picolibc), picolibc's libc.a, the import libraries of the modules
# these use themselves (channels, fs) and libgcc. Other
# modules a program calls are libraries it links like any other, by the
# module's name: target_link_libraries(lsmod PRIVATE modules) (-lmodules,
# Output/libmodules.so; DT_NEEDED only if it is used). The
# libraries come from a QOS build (./compile.sh, or ./build.sh programs);
# QOS_OUTPUT names another Output/. The executable is the ELF file for the
# disk (as linked, like the scripts' .prt); putting it onto a disk is
# qosfs's part (Output/qosfs/qosfs IMAGE put -x FILE bin/NAME).
#
# The code generation flags are the ones of tools/cxxflags.sh
# (QOS_PROGRAM_FLAGS), the link those of build_program in
# tools/build_lib.sh; keep them in sync.

set(CMAKE_SYSTEM_NAME QOS)	# cmake/Platform/QOS.cmake
set(CMAKE_SYSTEM_PROCESSOR i686)
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}")

get_filename_component(QOS_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
if(NOT QOS_OUTPUT)
	set(QOS_OUTPUT "${QOS_ROOT}/Output")
endif()
set(QOS_GCC_ROOT /opt/compiler-explorer/gcc-16.2.0 CACHE PATH "The gcc that builds QOS")
# -DCMAKE_CXX_COMPILER=/-DCMAKE_C_COMPILER= choose others (build_lib.sh: CXX)
if(NOT CMAKE_C_COMPILER)
	set(CMAKE_C_COMPILER ${QOS_GCC_ROOT}/bin/gcc)
endif()
if(NOT CMAKE_CXX_COMPILER)
	set(CMAKE_CXX_COMPILER ${QOS_GCC_ROOT}/bin/g++)
endif()
find_program(CMAKE_LINKER NAMES ld REQUIRED)
find_program(CMAKE_OBJDUMP NAMES objdump REQUIRED)
find_program(CMAKE_STRIP NAMES strip REQUIRED)

# The compiler checks only compile: their test programs aren't QOS programs
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

# picolibc and the ports (./ports.sh) installed in usr/: --sysroot for the
# compiler, and find_package / find_library / find_path search only there
# (programs, such as tools a build runs, on the build machine)
set(CMAKE_SYSROOT "${QOS_OUTPUT}/picolibc")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# See tools/cxxflags.sh for why each one
set(QOS_CODE_FLAGS "-m32 -march=i686 -Os -mpreferred-stack-boundary=2 -masm=intel -nostdlib -fno-builtin \
-fno-asynchronous-unwind-tables -fno-pic -fno-stack-protector -fcf-protection=none -fno-ident \
--param=min-pagesize=0 -ffunction-sections -fdata-sections -flto=auto -ffat-lto-objects")
set(CMAKE_C_FLAGS_INIT "${QOS_CODE_FLAGS}")
set(CMAKE_CXX_FLAGS_INIT "${QOS_CODE_FLAGS} -fno-exceptions -fno-rtti -fno-threadsafe-statics -std=c++26")
# -Os is in the flags above; the build types only add -g and -DNDEBUG, no
# optimisation level. Set in the cache, since CMake adds its own (-O3, -O2)
# to any *_INIT; -DCMAKE_C_FLAGS_RELEASE=... still overrides them.
foreach(language C CXX)
	set(CMAKE_${language}_FLAGS_DEBUG "-g" CACHE STRING "")
	set(CMAKE_${language}_FLAGS_RELEASE "-DNDEBUG" CACHE STRING "")
	set(CMAKE_${language}_FLAGS_RELWITHDEBINFO "-g -DNDEBUG" CACHE STRING "")
	set(CMAKE_${language}_FLAGS_MINSIZEREL "-DNDEBUG" CACHE STRING "")
	# QOS's headers ahead of gcc's (<filesystem>, libstdc++'s target headers)
	set(CMAKE_${language}_STANDARD_INCLUDE_DIRECTORIES "${QOS_ROOT}/Src/user/include"
		"${QOS_ROOT}/third_party/libstdc++" "${QOS_ROOT}/Src/cpp/include" "${QOS_ROOT}/third_party/fmt/include")
endforeach()

# The link: through the compiler driver, for the link-time optimisation
# (-flto: the driver runs GCC's plugin), with -nostdlib (else it would add
# the build machine's start files and libraries) and ld's own options as
# -Wl,: the programs' linker script, the start code
# (-u _start pulls crt0 out of the runtime library), then the program's
# objects and libraries (module import libraries by name, found in
# QOS_OUTPUT), then QOS's: the runtime, libposix and picolibc as a group
# (they use each other), the modules they use (randomness: getentropy),
# libgcc (64-bit division)
execute_process(COMMAND ${CMAKE_CXX_COMPILER} -m32 -print-libgcc-file-name
	OUTPUT_VARIABLE QOS_LIBGCC OUTPUT_STRIP_TRAILING_WHITESPACE)
set(QOS_PICOLIBC "${QOS_OUTPUT}/picolibc/usr/lib/libc.a")
set(QOS_SYSTEM_LIBRARIES "-Wl,--start-group ${QOS_OUTPUT}/libqosrt.a ${QOS_OUTPUT}/libposix.a ${QOS_PICOLIBC} -Wl,--end-group \
${QOS_OUTPUT}/libchannels.so ${QOS_OUTPUT}/libfs.so ${QOS_OUTPUT}/libnetsockets.so ${QOS_OUTPUT}/librandomness.so -Wl,--no-as-needed ${QOS_LIBGCC}")
# Everything a link may take in besides the program's own files: a project
# that wants its programs relinked when they change adds them to the
# targets' LINK_DEPENDS (Src/user/CMakeLists.txt does). All the import
# libraries programs may use (not events, debug, programs: for modules only)
set(QOS_LINK_DEPENDS "${QOS_ROOT}/Src/user/user.ld" "${QOS_OUTPUT}/libqosrt.a" "${QOS_OUTPUT}/libposix.a"
	"${QOS_PICOLIBC}")
foreach(module channels fs testmod ata modules serial acpi pci netsockets netdev netstack netterm randomness)
	list(APPEND QOS_LINK_DEPENDS "${QOS_OUTPUT}/lib${module}.so")
endforeach()
# ... and every build with this toolchain gets them (cmake/qos-link-depends.cmake)
set(CMAKE_PROJECT_INCLUDE "${CMAKE_CURRENT_LIST_DIR}/qos-link-depends.cmake")
foreach(language C CXX)
	# -rpath-link: a library's own imports (module import libraries, whose
	# soname is the module's name: libsyslog.so needs "netsockets") are found
	# in Output/imports, where import_library (tools/build_lib.sh) puts a
	# link by that name. cmake/qos-link.sh adds the shared libraries' own
	# libraries (libcurl.so's libssl.so), so that what they use from the C
	# library comes into the program too, and, for programs built with
	# -fexceptions, the libraries of exceptions
	set(CMAKE_${language}_LINK_EXECUTABLE
		"${QOS_ROOT}/cmake/qos-link.sh <CMAKE_${language}_COMPILER> <FLAGS> -nostdlib -no-pie -Wl,--build-id=none -Wl,-T,${QOS_ROOT}/Src/user/user.ld -Wl,--eh-frame-hdr -Wl,--gc-sections -Wl,--no-dynamic-linker -Wl,-z,now -Wl,--hash-style=sysv -Wl,-u,_start -Wl,-Map,<TARGET>.map -L${QOS_OUTPUT} -L${CMAKE_SYSROOT}/usr/lib -Wl,-rpath-link,${QOS_OUTPUT}/imports <LINK_FLAGS> <OBJECTS> -o <TARGET> -Wl,--as-needed <LINK_LIBRARIES> ${QOS_SYSTEM_LIBRARIES}")
endforeach()

# Shared libraries (add_library(NAME SHARED ...), compiled -fPIC, and
# linked with -fPIC too: the link-time optimisation generates the code
# there, and QOS_CODE_FLAGS' -fno-pic would make it position-dependent): ld
# -shared with a sysv hash table (the program loader looks symbols up
# through DT_HASH), every relocation at load (-z now), read-only after it
# (-z relro), code on pages of its own (-z separate-code); libgcc inside.
# What a library uses from the C library stays undefined: the loader binds
# it to the program's (one heap, one errno), which exports it.
foreach(language C CXX)
	set(CMAKE_${language}_CREATE_SHARED_LIBRARY
		"<CMAKE_${language}_COMPILER> <LANGUAGE_COMPILE_FLAGS> -fPIC -nostdlib -Wl,--build-id=none -shared <SONAME_FLAG><TARGET_SONAME> -Wl,--hash-style=sysv -Wl,-z,now -Wl,-z,relro -Wl,-z,separate-code -Wl,-z,noexecstack -Wl,-Map,<TARGET>.map -L${QOS_OUTPUT} -L${CMAKE_SYSROOT}/usr/lib <LINK_FLAGS> <OBJECTS> -o <TARGET> -Wl,--as-needed <LINK_LIBRARIES> -Wl,--no-as-needed ${QOS_LIBGCC}")
endforeach()
