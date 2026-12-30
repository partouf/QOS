# Argon2 from Monocypher, compiled in as in bin/passwd
add_executable(installer installer.cpp asked.cpp questions.cpp layout.cpp mbr_sector.cpp boot_volume.cpp
	../accounts/changes.cpp ../accounts/home.cpp ../accounts/password_hash.cpp ../pkg/monocypher.cpp ../sudo/passphrase.cpp
	../fdisk/partition_types.cpp ../mount/mounts_file.cpp ../mount/partition_ids.cpp ../mount/saving.cpp "${QOS_ROOT}/Src/cpp/common/guid.cpp")
target_link_libraries(installer PRIVATE ata randomness userenv)
