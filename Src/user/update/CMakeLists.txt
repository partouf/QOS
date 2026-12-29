# The signature code QKernel uses (Docs/Signing.md) and Monocypher, compiled
# in; for a package's files (Docs/Packages.md) pkg's manifest reader (with
# sajson) and SHA-256
add_executable(update update.cpp client.cpp daemon.cpp installing.cpp protocol.cpp monocypher.cpp
	${QOS_ROOT}/Src/cpp/signing/signed_file.cpp ${QOS_ROOT}/Src/cpp/signing/sha256.cpp
	${QOS_ROOT}/Src/user/pkg/manifest.cpp ${QOS_ROOT}/Src/user/pkg/package_versions.cpp)
target_include_directories(update PRIVATE ${QOS_ROOT}/Src/user/pkg)
target_include_directories(update SYSTEM PRIVATE ${QOS_ROOT}/third_party/sajson/include)
include(${QOS_ROOT}/cmake/FsOldOrNew.cmake)	# it brings a new fs, so it runs on the old one too
qos_fs_old_or_new(update)
