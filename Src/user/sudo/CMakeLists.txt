# sudo needs libssh (./ports.sh libssh, as sbin/sshd): OpenSSH's private key
# format and SSH signatures (sshsig_sign). The protocol is sudod's.
find_library(SSH_LIBRARY NAMES libssh.a ssh)
find_path(SSH_INCLUDE_DIR libssh/libssh.h)
add_executable(sudo sudo.cpp passphrase.cpp key_file.cpp ../sudod/protocol.cpp)
target_include_directories(sudo PRIVATE "${SSH_INCLUDE_DIR}")
target_compile_definitions(sudo PRIVATE LIBSSH_STATIC=1)
# libssh guards its state with pthread mutexes (libpthread)
find_package(Threads REQUIRED)
target_link_libraries(sudo PRIVATE "${SSH_LIBRARY}" crypto z Threads::Threads)
# OpenSSL's randomness (getentropy)
target_link_options(sudo PRIVATE -Wl,--no-as-needed,-lrandomness,--as-needed)
