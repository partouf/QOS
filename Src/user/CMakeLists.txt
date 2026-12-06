# The user programs, built with CMake (cmake/qos-toolchain.cmake,
# Docs/Build.md): the scripts' build_program (tools/build_lib.sh) builds
# each one here, in Output/cmake. By hand:
#
#   cmake -S Src/user -B Output/cmake -G Ninja
#   cmake --build Output/cmake                 # every program
#
# Putting them onto the disk is the scripts' part (build.sh, compile.sh).
#
# Needs QOS's libraries first (./compile.sh, or ./build.sh programs): the
# runtime, libposix, picolibc (Output/picolibc) and the modules' import
# libraries come from Output/.
# Every directory here with a CMakeLists.txt is a program (which ones go
# onto the disk, and in which order: PROGRAMS in tools/build_lib.sh).
cmake_minimum_required(VERSION 3.25)

if(NOT CMAKE_TOOLCHAIN_FILE)
	set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_LIST_DIR}/../../cmake/qos-toolchain.cmake")
endif()

project(qos_programs C CXX)

# tools/cxxflags.sh's QOS_WARNINGS
add_compile_options(-Wall -Wextra -Wno-unused-parameter -Wno-unused-variable)

file(GLOB program_lists CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/*/CMakeLists.txt")
foreach(program_list IN LISTS program_lists)
	get_filename_component(program_dir "${program_list}" DIRECTORY)
	get_filename_component(program "${program_dir}" NAME)
	add_subdirectory(${program})
	# relinked when what the toolchain links in changes (it can't say so itself)
	set_property(TARGET ${program} APPEND PROPERTY LINK_DEPENDS ${QOS_LINK_DEPENDS})
endforeach()
