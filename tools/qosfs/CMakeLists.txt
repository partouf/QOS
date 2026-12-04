# qosfs: reads and writes QOS file system images on the build machine.
#
#   cmake -S tools/qosfs -B Output/qosfs -G Ninja
#   cmake --build Output/qosfs
#   Output/qosfs/qosfs Output/qos.img ls
#
# Uses gcc 16.2 from /opt/compiler-explorer unless another compiler is
# given (-DCMAKE_CXX_COMPILER=... or CXX=...).
cmake_minimum_required(VERSION 3.28)

set(QOSFS_DEFAULT_CXX /opt/compiler-explorer/gcc-16.2.0/bin/g++)
if(NOT DEFINED CMAKE_CXX_COMPILER AND NOT DEFINED ENV{CXX} AND EXISTS ${QOSFS_DEFAULT_CXX})
	set(CMAKE_CXX_COMPILER ${QOSFS_DEFAULT_CXX})
endif()

project(qosfs LANGUAGES CXX)

if(NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# The file system itself, without the command line: format, image, tables, paths.
add_library(qosfs_core STATIC
	src/format.cpp
	src/image.cpp
	src/file_system.cpp
	src/path.cpp
	src/host_file.cpp
)
target_include_directories(qosfs_core PUBLIC src)
target_compile_features(qosfs_core PUBLIC cxx_std_23)
target_compile_options(qosfs_core PUBLIC -Wall -Wextra -Wpedantic -Wconversion -Wshadow)

add_executable(qosfs
	src/main.cpp
	src/read_commands.cpp
	src/write_commands.cpp
	src/check_command.cpp
)
target_link_libraries(qosfs PRIVATE qosfs_core)
# The compiler's libstdc++ isn't on the system's library path: link it in.
target_link_options(qosfs PRIVATE -static-libstdc++ -static-libgcc)
