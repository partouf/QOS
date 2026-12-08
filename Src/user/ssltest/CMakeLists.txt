# Needs the port openssl (./ports.sh openssl: lib/libcrypto.so); without it
# the program only says so
find_package(OpenSSL QUIET)
if(OpenSSL_FOUND)
	add_executable(ssltest ssltest.cpp)
	target_link_libraries(ssltest PRIVATE OpenSSL::Crypto)
else()
	add_executable(ssltest no_openssl.cpp)
endif()
