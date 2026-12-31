# Needs the port openssl, as hashsum does
find_package(OpenSSL QUIET)
if(OpenSSL_FOUND)
	add_executable(disksum disksum.cpp)
	target_link_libraries(disksum PRIVATE OpenSSL::Crypto ata probe)
endif()
