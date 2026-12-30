# Argon2 from Monocypher, compiled in as in bin/passwd
add_executable(installer installer.cpp asked.cpp questions.cpp layout.cpp mbr_sector.cpp boot_volume.cpp
	network.cpp network_text.cpp running.cpp unneeded_modules.cpp ../hardware/module_file.cpp ../hardware/matching.cpp ../hardware/this_machine.cpp "${QOS_ROOT}/Src/modules/netstack/ip/ipv4.cpp" "${QOS_ROOT}/Src/modules/netstack/ip/checksum.cpp"
	../accounts/changes.cpp ../accounts/home.cpp ../accounts/password_hash.cpp ../pkg/monocypher.cpp ../sudo/passphrase.cpp
	../fdisk/partition_types.cpp ../mount/mounts_file.cpp ../mount/partition_ids.cpp ../mount/saving.cpp "${QOS_ROOT}/Src/cpp/common/guid.cpp")
target_link_libraries(installer PRIVATE ata netdev netstack pci randomness userenv)
include(${QOS_ROOT}/cmake/OptionalModules.cmake)
qos_optional_modules(installer usb)
target_include_directories(installer PRIVATE "${QOS_ROOT}/Src/modules/netstack")
