# Argon2 from Monocypher, compiled in as in sbin/pkg
add_executable(passwd passwd.cpp password_hash.cpp ../accounts/changes.cpp ../sudo/passphrase.cpp ../pkg/monocypher.cpp)
target_link_libraries(passwd PRIVATE userenv randomness)
