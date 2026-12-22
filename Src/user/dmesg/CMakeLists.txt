add_executable(dmesg dmesg.cpp)
target_link_libraries(dmesg PRIVATE -ldebug)	# -l: "debug" alone is CMake's keyword
