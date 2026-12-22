add_executable(fdisk fdisk.cpp partition_types.cpp free_space.cpp "${QOS_ROOT}/Src/cpp/common/guid.cpp")
target_link_libraries(fdisk PRIVATE ata)
