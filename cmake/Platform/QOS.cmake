# CMake's platform for QOS (CMAKE_SYSTEM_NAME QOS, set by
# cmake/qos-toolchain.cmake, which puts this directory on
# CMAKE_MODULE_PATH): CMake's generic settings, and shared libraries,
# which QOS's program loader binds (qos/kernel/program.h).

set(CMAKE_SHARED_LIBRARY_PREFIX "lib")
set(CMAKE_SHARED_LIBRARY_SUFFIX ".so")
set(CMAKE_STATIC_LIBRARY_PREFIX "lib")
set(CMAKE_STATIC_LIBRARY_SUFFIX ".a")
set(CMAKE_EXECUTABLE_SUFFIX "")
set_property(GLOBAL PROPERTY TARGET_SUPPORTS_SHARED_LIBS TRUE)
set(CMAKE_DL_LIBS "")
# Shared libraries are named NAME.so, without a version (SOVERSION, VERSION:
# libz.so, not libz.so.1): QOS has no symbolic links, and file names have
# at most 12 characters
set(CMAKE_PLATFORM_NO_VERSIONED_SONAME 1)
foreach(language C CXX)
	# the link is ld itself (the toolchain's rules): its option, not gcc's -Wl,
	set(CMAKE_SHARED_LIBRARY_SONAME_${language}_FLAG "-Wl,-soname,")
	set(CMAKE_SHARED_LIBRARY_CREATE_${language}_FLAGS "")
	set(CMAKE_SHARED_LIBRARY_RUNTIME_${language}_FLAG "")
endforeach()

# /usr in the sysroot (picolibc, the ports)
set(CMAKE_SYSTEM_PREFIX_PATH /usr)
