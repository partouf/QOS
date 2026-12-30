# sshd needs libssh (./ports.sh libssh, after openssl and zlib: libssh.a
# and its headers in the sysroot); without it the program only says so
# (no_libssh.cpp). WITH_SERVER: libssh/sftp.h declares its SFTP server only then
find_library(SSH_LIBRARY NAMES libssh.a ssh)
find_path(SSH_INCLUDE_DIR libssh/libssh.h)
if(SSH_LIBRARY AND SSH_INCLUDE_DIR)
	add_executable(sshd sshd.cpp authorized_keys.cpp host_key.cpp relay.cpp sessions.cpp sftp_handles.cpp sftp_server.cpp
		signed_logins.cpp user_programs.cpp ../sudod/client.cpp ../sudod/protocol.cpp)
	target_include_directories(sshd PRIVATE "${SSH_INCLUDE_DIR}")
	target_compile_definitions(sshd PRIVATE LIBSSH_STATIC=1 WITH_SERVER=1)
	# libssh guards its state with pthread mutexes (libpthread)
	find_package(Threads REQUIRED)
	target_link_libraries(sshd PRIVATE "${SSH_LIBRARY}" crypto z Threads::Threads)
	# signed_logins.cpp, sftp_server.cpp
	target_link_options(sshd PRIVATE -Wl,--wrap=ssh_pki_signature_verify,--wrap=ssh_channel_write,--wrap=ssh_channel_send_eof,--wrap=ssh_channel_close)
	# OpenSSL's randomness (getentropy) and libposix's sockets
	target_link_options(sshd PRIVATE -Wl,--no-as-needed,-lnetsockets,-lrandomness,--as-needed)
else()
	add_executable(sshd no_libssh.cpp)
endif()
# a POSIX program: errno allowed (Src/user/CMakeLists.txt)
set_property(TARGET sshd PROPERTY QOS_POSIX ON)
