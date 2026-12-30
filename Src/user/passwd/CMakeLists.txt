# Argon2 from Monocypher, compiled in as in sbin/pkg
add_executable(passwd passwd.cpp ../accounts/password_hash.cpp ../accounts/changes.cpp
	../accounts/through_sudo.cpp ../sudod/client.cpp ../sudod/protocol.cpp ../sudo/passphrase.cpp ../pkg/monocypher.cpp)
target_link_libraries(passwd PRIVATE userenv randomness)
