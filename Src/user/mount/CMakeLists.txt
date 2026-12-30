add_executable(mount mount.cpp mounts_file.cpp partition_ids.cpp saving.cpp ../fdisk/partition_types.cpp
	"${QOS_ROOT}/Src/cpp/common/guid.cpp")
target_link_libraries(mount PRIVATE ata)
