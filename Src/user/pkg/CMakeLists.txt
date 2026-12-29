# pkg: the package manager (Docs/Packages.md), sbin/pkg. On libbindist
# (libraries/bindist: libcurl, libcrypto), zlib (lib/libz.so) for the
# archives, sajson for the manifests, Monocypher and QOS's signed-file code
# for their signatures, libsolv (static, the port libsolv) for resolving,
# the module modules for what the system has. Without the ports openssl,
# curl, zlib, libstdcxx and libsolv a stub that says so.
find_library(ZLIB_LIBRARY z)
find_library(SOLV_LIBRARY solv)
if(TARGET bindist AND ZLIB_LIBRARY AND SOLV_LIBRARY)
	get_target_property(bindist_type bindist TYPE)
endif()
if(bindist_type STREQUAL "STATIC_LIBRARY")
	add_executable(pkg pkg.cpp archive.cpp cache.cpp commands.cpp files.cpp installing.cpp layout.cpp manifest.cpp
		package_versions.cpp version_order.cpp records.cpp resolver.cpp running_system.cpp signatures.cpp system_files.cpp tar_reader.cpp monocypher.cpp
		${QOS_ROOT}/Src/user/update/protocol.cpp
		${QOS_ROOT}/Src/cpp/signing/signed_file.cpp ${QOS_ROOT}/Src/user/ln/links_file.cpp)
	target_include_directories(pkg SYSTEM PRIVATE ${QOS_ROOT}/third_party/sajson/include)
	target_include_directories(pkg PRIVATE ${QOS_ROOT}/Src/user/ln)	# links_file.h: etc/links.conf, as ln writes it
	target_include_directories(pkg PRIVATE ${QOS_ROOT}/Src/user/update)	# protocol.h: sbin/update's requests
	target_link_libraries(pkg PRIVATE bindist "${ZLIB_LIBRARY}" "${SOLV_LIBRARY}" modules)
	include(${QOS_ROOT}/cmake/FsOldOrNew.cmake)	# it brings a new fs, so it runs on the old one too
	qos_fs_old_or_new(pkg)
else()
	add_executable(pkg no_ports.cpp)
endif()
