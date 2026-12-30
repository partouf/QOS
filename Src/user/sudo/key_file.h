#pragma once
// The private key file sudo signs with: OpenSSH's format, protected by a
// passphrase (ssh-keygen -t ed25519, or sbin/sudokey). Shared by sbin/sudo
// and sbin/sudokey.
#include <libssh/libssh.h>

#include <optional>
#include <string>
#include <string_view>

namespace sudo::key_file {

// The system's key, made at installation by sbin/sudokey
constexpr std::string_view DEFAULT_PATH = "/etc/sudo_key";

// The key of a user ("/users/anna.key", sbin/sudokey -u)
std::string users_path(std::string_view name);

// The key of the user this program runs as, if there is one; else DEFAULT_PATH
std::string own_path();

// The file's text (path as a person gives it); nullopt if there is none
std::optional<std::string> read(std::string_view path);

// The private key in text, unlocked with passphrase; nullptr if it isn't
// one or the passphrase is wrong. Free it with ssh_key_free.
ssh_key unlock(const std::string &text, const std::string &passphrase);

} // namespace sudo::key_file
