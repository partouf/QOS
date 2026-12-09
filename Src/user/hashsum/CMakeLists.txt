# Needs the port openssl (./ports.sh openssl: lib/libcrypto.so); without it
# the program only says so
find_package(OpenSSL QUIET)
if(OpenSSL_FOUND)
	add_executable(hashsum hashsum.cpp)
	target_link_libraries(hashsum PRIVATE OpenSSL::Crypto)
else()
	add_executable(hashsum no_openssl.cpp)
endif()
