# smb needs libsmb2 (./ports.sh libsmb2: libsmb2.a and its headers in the
# sysroot); without it the program only says so (no_libsmb2.cpp)
find_library(SMB2_LIBRARY NAMES libsmb2.a smb2)
find_path(SMB2_INCLUDE_DIR smb2/libsmb2.h)
if(SMB2_LIBRARY AND SMB2_INCLUDE_DIR)
	add_executable(smb smb.cpp connection.cpp credentials.cpp listing.cpp places.cpp transfer.cpp)
	target_include_directories(smb PRIVATE "${SMB2_INCLUDE_DIR}")
	target_link_libraries(smb PRIVATE "${SMB2_LIBRARY}")
	# libposix's sockets and getentropy
	target_link_options(smb PRIVATE -Wl,--no-as-needed,-lnetsockets,-lrandomness,--as-needed)
else()
	add_executable(smb no_libsmb2.cpp)
endif()
