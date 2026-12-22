# sudokey needs libssh (./ports.sh libssh, as sbin/sshd): Ed25519 keys,
# OpenSSH's key format, its bcrypt_pbkdf; and OpenSSL's AES and base64
find_library(SSH_LIBRARY NAMES libssh.a ssh)
find_path(SSH_INCLUDE_DIR libssh/libssh.h)
add_executable(sudokey sudokey.cpp openssh_key.cpp ../sudo/passphrase.cpp ../sudo/key_file.cpp)
target_include_directories(sudokey PRIVATE "${SSH_INCLUDE_DIR}")
target_compile_definitions(sudokey PRIVATE LIBSSH_STATIC=1)
# libssh guards its state with pthread mutexes (libpthread)
find_package(Threads REQUIRED)
target_link_libraries(sudokey PRIVATE "${SSH_LIBRARY}" crypto z Threads::Threads randomness)
# OpenSSL's randomness (getentropy)
target_link_options(sudokey PRIVATE -Wl,--no-as-needed,-lrandomness,--as-needed)
