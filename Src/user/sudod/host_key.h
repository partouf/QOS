#pragma once
// sbin/sshd's host key, made here since sshd's clearance can't write etc.
// Anyone may ask (protocol.h: HOST_KEY): the key isn't the caller's, and one
// that is there stays.
#include <string>
#include <string_view>

namespace sudod::host_key {

constexpr std::string_view PATH = "etc/sshd_key";	// as fs takes it; OpenSSH's private key format

// Why there is none now; empty if there is one
std::string make_if_missing();

} // namespace sudod::host_key
