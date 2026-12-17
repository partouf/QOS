add_executable(partitions partitions.cpp "${QOS_ROOT}/Src/cpp/common/guid.cpp")
target_link_libraries(partitions PRIVATE ata)
