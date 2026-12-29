# qos_fs_old_or_new(PROGRAM): PROGRAM also runs on an fs of before its
# 64-bit sizes (Src/cpp/interfaces/fs_old_or_new.cpp). 64-bit programs only:
# the names below have size_t as m.
function(qos_fs_old_or_new program)
	if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
		return()
	endif()
	set(source ${QOS_ROOT}/Src/cpp/interfaces/fs_old_or_new.cpp)
	target_sources(${program} PRIVATE ${source})
	set_source_files_properties(${source} PROPERTIES COMPILE_OPTIONS "-fPIC")
	set(view St17basic_string_viewIcSt11char_traitsIcEE)
	set(buffer St4spanIcLm18446744073709551615EE)
	set(data St4spanIKcLm18446744073709551615EE)
	foreach(name 4readE${view}m${buffer} 5writeE${view}m${data} 8truncateE${view}m 4sizeE${view}
			6statusE${view}${buffer}S5_ 5entryE${view}j${buffer}S5_ 11mount_pointEj${buffer}S1_)
		target_link_options(${program} PRIVATE "LINKER:--wrap=_ZN2fs${name}")
	endforeach()
endfunction()
