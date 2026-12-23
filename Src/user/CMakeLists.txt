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

# The libraries for programs (libraries/NAME: lib/libNAME.so; LIBRARIES in
# tools/build_lib.sh), before the programs that link them
file(GLOB library_lists CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/libraries/*/CMakeLists.txt")
foreach(library_list IN LISTS library_lists)
	get_filename_component(library_dir "${library_list}" DIRECTORY)
	get_filename_component(library "${library_dir}" NAME)
	add_subdirectory(libraries/${library})
	set_property(TARGET ${library} APPEND PROPERTY LINK_DEPENDS ${QOS_LINK_DEPENDS})
endforeach()

file(GLOB program_lists CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/*/CMakeLists.txt")
foreach(program_list IN LISTS program_lists)
	get_filename_component(program_dir "${program_list}" DIRECTORY)
	get_filename_component(program "${program_dir}" NAME)
	add_subdirectory(${program})
	# relinked when what the toolchain links in changes (it can't say so itself)
	set_property(TARGET ${program} APPEND PROPERTY LINK_DEPENDS ${QOS_LINK_DEPENDS})
	# errno is refused in QOS's own programs (compat/posix/errno_warning.h);
	# a POSIX program (a test of the POSIX calls, a layer for ported code)
	# says so in its CMakeLists.txt:
	#   set_property(TARGET NAME PROPERTY QOS_POSIX ON)
	get_property(is_posix TARGET ${program} PROPERTY QOS_POSIX)
	if(NOT is_posix)
		target_compile_options(${program} PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,GNU>:-ftrack-macro-expansion=0>
			-Werror=deprecated-declarations
			-include "${CMAKE_CURRENT_LIST_DIR}/compat/posix/errno_warning.h")
	endif()
endforeach()
