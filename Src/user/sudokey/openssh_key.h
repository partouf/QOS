#pragma once
// A private key in OpenSSH's format ("openssh-key-v1", OpenSSH's
// PROTOCOL.key), encrypted with aes256-ctr under a key made from the
// passphrase by bcrypt_pbkdf with as many rounds as asked for: libssh's
// export always takes 16, the number ssh-keygen takes by default, and the
// file is readable by everyone, so sudokey takes more (ROUNDS) to make
// guessing slower. ssh-keygen and libssh read it as any such key. Only
// Ed25519 keys.
#include <libssh/libssh.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace sudokey::openssh_key {

constexpr std::uint32_t ROUNDS = 64;

// key's private key file, protected by passphrase; nullopt if key isn't
// an Ed25519 private key or something fails
std::optional<std::string> encrypted(ssh_key key, std::string_view passphrase, std::uint32_t rounds);

} // namespace sudokey::openssh_key
