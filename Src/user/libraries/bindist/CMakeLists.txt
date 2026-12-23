# libbindist: a client of the BinDist API (include/bindist/client.h,
# Docs/Packages.md), static: linked into the programs that use it
# (target_link_libraries(NAME PRIVATE bindist)), so it takes no place in
# lib/. Needs the ports openssl and curl (lib/libcrypto.so, lib/libcurl.so)
# and libstdcxx (libstdc++.a: std::map's and std::set's tree code, which
# the headers leave out); without them there is no library, and its
# programs say so.
# responses.cpp, settings.cpp and types.cpp are pure (the host test bindist).
find_package(OpenSSL QUIET)
find_package(CURL CONFIG QUIET)
find_library(STDCXX_LIBRARY stdc++)
if(OpenSSL_FOUND AND CURL_FOUND AND STDCXX_LIBRARY)
	add_library(bindist STATIC client.cpp responses.cpp settings.cpp sha256.cpp types.cpp)
	target_include_directories(bindist PUBLIC include)
	target_include_directories(bindist SYSTEM PRIVATE ${QOS_ROOT}/third_party/sajson/include)
	# libcurl's sockets are libposix's on the module netsockets; picolibc's
	# arc4random (OpenSSL's seeding) the module randomness
	target_link_libraries(bindist PUBLIC CURL::libcurl OpenSSL::Crypto netsockets randomness "${STDCXX_LIBRARY}")
else()
	# a target all the same (Src/user/CMakeLists.txt sets properties on it)
	add_library(bindist INTERFACE)
	target_compile_definitions(bindist INTERFACE QOS_NO_BINDIST=1)
endif()
