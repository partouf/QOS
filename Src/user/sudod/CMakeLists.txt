# sudod needs libssh (./ports.sh libssh, as sbin/sshd): SSH signatures
# (sshsig_verify) and OpenSSH's public keys
find_library(SSH_LIBRARY NAMES libssh.a ssh)
find_path(SSH_INCLUDE_DIR libssh/libssh.h)
add_executable(sudod sudod.cpp sessions.cpp commands.cpp allowed_keys.cpp allowed_lines.cpp user_requests.cpp logins.cpp passwd_lines.cpp
	identities.cpp ssh_logins.cpp ssh_proof.cpp users_files.cpp host_key.cpp ../sshd/authorized_keys.cpp
	protocol.cpp ../accounts/password_hash.cpp ../accounts/changes.cpp ../accounts/home.cpp ../pkg/monocypher.cpp)
target_include_directories(sudod PRIVATE "${SSH_INCLUDE_DIR}")
target_compile_definitions(sudod PRIVATE LIBSSH_STATIC=1)
# libssh guards its state with pthread mutexes (libpthread)
find_package(Threads REQUIRED)
target_link_libraries(sudod PRIVATE "${SSH_LIBRARY}" crypto z Threads::Threads randomness programs userenv channels)
# OpenSSL's randomness (getentropy)
target_link_options(sudod PRIVATE -Wl,--no-as-needed,-lrandomness,--as-needed)
