# Included after every project() (CMAKE_PROJECT_INCLUDE, set by
# qos-toolchain.cmake): at the end of the top directory, every executable
# and shared library of the build gets QOS_LINK_DEPENDS (the runtime,
# libposix, the C library, the modules' import libraries) as LINK_DEPENDS,
# so it is linked again when one of them changes. Src/user does that
# itself; the ports' own CMake files (Lua's, zlib's, curl's) don't, and
# their programs kept a libposix from before.
include_guard(GLOBAL)

function(qos_add_link_depends directory)
	get_property(targets DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
	foreach(target IN LISTS targets)
		get_target_property(type ${target} TYPE)
		if(type STREQUAL "EXECUTABLE" OR type STREQUAL "SHARED_LIBRARY" OR type STREQUAL "MODULE_LIBRARY")
			set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS ${QOS_LINK_DEPENDS})
		endif()
	endforeach()
	get_property(subdirectories DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
	foreach(subdirectory IN LISTS subdirectories)
		qos_add_link_depends("${subdirectory}")
	endforeach()
endfunction()

cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL qos_add_link_depends "${CMAKE_SOURCE_DIR}")
