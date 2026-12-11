# Needs the port crosscables (./ports.sh libstdcxx crosscables: libGroundfloor.a
# and libJumpropes.a in the sysroot); without it the program only says so.
# Crosscables throws (-fexceptions), threads with pthreads (libpthread),
# Jumpropes uses sockets (netsockets), picolibc's arc4random getentropy
# (randomness)
find_library(GROUNDFLOOR Groundfloor)
find_library(JUMPROPES Jumpropes)
if(GROUNDFLOOR AND JUMPROPES)
	add_executable(cctest cctest.cpp)
	target_compile_options(cctest PRIVATE -fexceptions)
	find_package(Threads REQUIRED)
	# randomness: picolibc's arc4random (getentropy)
	target_link_libraries(cctest PRIVATE "${JUMPROPES}" "${GROUNDFLOOR}" Threads::Threads netsockets randomness)
	# Jumpknots (TLS sockets, the port openssl's lib/libssl.so): HTTPS too
	find_library(JUMPKNOTS Jumpknots)
	find_package(OpenSSL QUIET)
	if(JUMPKNOTS AND OpenSSL_FOUND)
		target_compile_definitions(cctest PRIVATE CCTEST_JUMPKNOTS=1)
		target_link_libraries(cctest PRIVATE "${JUMPKNOTS}" OpenSSL::SSL OpenSSL::Crypto)
	endif()
else()
	add_executable(cctest no_crosscables.cpp)
endif()
