#pragma once
// What a client's key signed to log in, and its signature, as sbin/sudod
// wants them to check for itself: libssh checks a signature and doesn't hand
// it on, so its check goes through here (the linker's --wrap, CMakeLists.txt)
#include <libssh/libssh.h>

#include <optional>
#include <string>

namespace sshd::signed_logins {

struct Signed {
	std::string text;
	std::string signature;
};

// The one libssh found right last, if that was session's: ask at once, in
// the callback it leads to
std::optional<Signed> take(ssh_session session);

} // namespace sshd::signed_logins
