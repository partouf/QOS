# CMake toolchain file for QOS user programs (32-bit, ring 3, QOS's own
# runtime): with it a plain add_executable builds a QOS program, C or C++.
#
#   cmake -S DIR -B BUILD -G Ninja -DCMAKE_TOOLCHAIN_FILE=/opt/git/qos/cmake/qos-toolchain.cmake
#
# The compilers are QOS's, i686-qos-gcc and i686-qos-g++ (made by
# tools/make_toolchain.sh in QOS_OUTPUT/toolchain, here too if missing):
# they bring QOS's code flags, headers, sysroot (picolibc and the ports,
# ./ports.sh) and link (the programs' linker script; -lc, QOS's C library:
# the runtime, libposix, picolibc and the modules channels and fs; libgcc;
# and the libraries that shared libraries need), so this file only adds what is
# CMake's: the platform (cmake/Platform/QOS.cmake), -Os, where find_*
# search, the map files and the relinking when QOS's libraries change.
# Other modules a program calls (netsockets and randomness too, when only
# libposix calls them: sockets, getentropy) are libraries it links like
# any other, by the module's name: target_link_libraries(lsmod PRIVATE modules)
# (-lmodules, Output/libmodules.so; DT_NEEDED only if it is used). The
# libraries come from a QOS build (./compile.sh, or ./build.sh programs);
# QOS_OUTPUT names another Output/. The executable is the ELF file for the
# disk (as linked, like the scripts' .prt); putting it onto a disk is
# qosfs's part (Output/qosfs/qosfs IMAGE put -x FILE bin/NAME).

set(CMAKE_SYSTEM_NAME QOS)	# cmake/Platform/QOS.cmake
# QOS_ARCH=x86_64 (with QOS_OUTPUT .../Output/x86_64): the 64-bit image's
# programs (Docs/LongMode.md), with x86_64-qos-gcc and x86_64-qos-g++. Both
# as -D options or in the environment (ports.sh hands its recipes theirs);
# kept in the cache, so a configure ninja starts again keeps them.
if(NOT QOS_ARCH)
	if(DEFINED ENV{QOS_ARCH})
		set(QOS_ARCH "$ENV{QOS_ARCH}")
	else()
		set(QOS_ARCH i686)
	endif()
endif()
set(QOS_ARCH "${QOS_ARCH}" CACHE STRING "QOS's architecture for programs: i686, or x86_64 (the 64-bit image)")
set(CMAKE_SYSTEM_PROCESSOR ${QOS_ARCH})
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}")

get_filename_component(QOS_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
if(NOT QOS_OUTPUT)
	if(DEFINED ENV{QOS_OUTPUT})
		set(QOS_OUTPUT "$ENV{QOS_OUTPUT}")
	else()
		set(QOS_OUTPUT "${QOS_ROOT}/Output")
	endif()
endif()
set(QOS_OUTPUT "${QOS_OUTPUT}" CACHE PATH "QOS's Output/ (Output/x86_64 for the 64-bit image)")
# ... and the projects CMake makes to try the compiler (its include
# directories among them) read this file with them too
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES QOS_ARCH QOS_OUTPUT)
set(QOS_TOOLCHAIN "${QOS_OUTPUT}/toolchain/bin")
if(NOT EXISTS "${QOS_TOOLCHAIN}/${QOS_ARCH}-qos-g++")
	execute_process(COMMAND env QOS_OUTPUT=${QOS_OUTPUT} QOS_ARCH=${QOS_ARCH} "${QOS_ROOT}/tools/make_toolchain.sh"
		OUTPUT_QUIET COMMAND_ERROR_IS_FATAL ANY)
endif()
# -DCMAKE_CXX_COMPILER=/-DCMAKE_C_COMPILER= choose others
if(NOT CMAKE_C_COMPILER)
	set(CMAKE_C_COMPILER "${QOS_TOOLCHAIN}/${QOS_ARCH}-qos-gcc")
endif()
if(NOT CMAKE_CXX_COMPILER)
	set(CMAKE_CXX_COMPILER "${QOS_TOOLCHAIN}/${QOS_ARCH}-qos-g++")
endif()
find_program(CMAKE_LINKER NAMES ld REQUIRED)
find_program(CMAKE_OBJDUMP NAMES objdump REQUIRED)
find_program(CMAKE_STRIP NAMES strip REQUIRED)

# The compiler checks only compile: their test programs aren't QOS programs
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

# So FindThreads (find_package(Threads), Threads::Threads) can't find out by
# linking where pthread_create is (every check would pass): told here. Not
# in the C library; in libpthread (Output/libpthread.a, -lpthread), not
# libpthreads
set(CMAKE_HAVE_LIBC_PTHREAD "" CACHE INTERNAL "pthread_create in the C library")
set(CMAKE_HAVE_PTHREADS_CREATE "" CACHE INTERNAL "pthread_create in libpthreads")
set(CMAKE_HAVE_PTHREAD_CREATE 1 CACHE INTERNAL "pthread_create in libpthread")

# picolibc and the ports (./ports.sh) installed in usr/: the compilers'
# sysroot, and find_package / find_library / find_path search only there
# (programs, such as tools a build runs, on the build machine)
set(CMAKE_SYSROOT "${QOS_OUTPUT}/picolibc")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# The compilers give no optimisation level; QOS's programs are built -Os
# (tools/cxxflags.sh). The build types only add -g and -DNDEBUG. Set in the
# cache, since CMake adds its own (-O3, -O2) to any *_INIT;
# -DCMAKE_C_FLAGS_RELEASE=... still overrides them.
set(CMAKE_C_FLAGS_INIT "-Os")
set(CMAKE_CXX_FLAGS_INIT "-Os")
foreach(language C CXX)
	set(CMAKE_${language}_FLAGS_DEBUG "-g" CACHE STRING "")
	set(CMAKE_${language}_FLAGS_RELEASE "-DNDEBUG" CACHE STRING "")
	set(CMAKE_${language}_FLAGS_RELWITHDEBINFO "-g -DNDEBUG" CACHE STRING "")
	set(CMAKE_${language}_FLAGS_MINSIZEREL "-DNDEBUG" CACHE STRING "")
	# The sysroot's headers are the compilers' own: never as -isystem (which
	# would put them ahead of libstdc++'s, and break its #include_next)
	list(APPEND CMAKE_${language}_IMPLICIT_INCLUDE_DIRECTORIES "${CMAKE_SYSROOT}/usr/include")
endforeach()

# Everything a link may take in besides the program's own files: a project
# that wants its programs relinked when they change adds them to the
# targets' LINK_DEPENDS (Src/user/CMakeLists.txt does). All the import
# libraries programs may use (not events, debug, programs: for modules only)
set(QOS_PICOLIBC "${QOS_OUTPUT}/picolibc/usr/lib/libc.a")
set(QOS_LINK_DEPENDS "${QOS_ROOT}/Src/user/user.ld" "${QOS_OUTPUT}/libqosrt.a" "${QOS_OUTPUT}/libposix.a"
	"${QOS_OUTPUT}/libpthread.a"
	"${QOS_PICOLIBC}" "${QOS_OUTPUT}/toolchain/qos.specs" "${QOS_OUTPUT}/toolchain/lib/libc.so")
foreach(module channels fs userenv testmod ata modules serial acpi pci netsockets netdev netstack netterm randomness threads memory)
	list(APPEND QOS_LINK_DEPENDS "${QOS_OUTPUT}/lib${module}.so")
endforeach()
# ... and every build with this toolchain gets them (cmake/qos-link-depends.cmake)
set(CMAKE_PROJECT_INCLUDE "${CMAKE_CURRENT_LIST_DIR}/qos-link-depends.cmake")
foreach(language C CXX)
	set(CMAKE_${language}_LINK_EXECUTABLE
		"<CMAKE_${language}_COMPILER> <FLAGS> <CMAKE_${language}_LINK_FLAGS> -Wl,-Map,<TARGET>.map <LINK_FLAGS> <OBJECTS> -o <TARGET> <LINK_LIBRARIES>")
endforeach()

# Shared libraries (add_library(NAME SHARED ...)): the compilers' -shared
# (Docs/Build.md: ld -shared with a sysv hash table, every relocation at
# load, read-only after it, libgcc inside, the C library left to the
# program's), compiled and linked -fPIC (the link-time optimisation
# generates the code at the link)
foreach(language C CXX)
	set(CMAKE_${language}_CREATE_SHARED_LIBRARY
		"<CMAKE_${language}_COMPILER> <LANGUAGE_COMPILE_FLAGS> -shared <SONAME_FLAG><TARGET_SONAME> -Wl,-Map,<TARGET>.map <LINK_FLAGS> <OBJECTS> -o <TARGET> <LINK_LIBRARIES>")
endforeach()
