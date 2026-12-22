add_executable(mkfs mkfs.cpp fat32_format.cpp)
target_link_libraries(mkfs PRIVATE ata randomness)
