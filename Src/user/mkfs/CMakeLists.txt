# ext4's structures and checksums are the module fs's
add_executable(mkfs mkfs.cpp fat32_format.cpp ext4_format.cpp "${CMAKE_SOURCE_DIR}/../modules/fs/ext4/ext4_checksums.cpp"
	"${CMAKE_SOURCE_DIR}/../cpp/common/cpuid.cpp")
target_include_directories(mkfs PRIVATE "${CMAKE_SOURCE_DIR}/../modules/fs")
target_link_libraries(mkfs PRIVATE ata randomness)
