// sshd [PORT]: an SSH server (libssh, the port; Src/user/sshd), on PORT
// (default 22), for good. It serves one client at a time; a client logs
// in with a public key listed in etc/ssh_allow (OpenSSH's authorized_keys
// format) and runs commands, which bin/sh carries out ("ssh HOST 'ls
// etc'": its output, errors and exit status come back). No interactive
// logins yet: QOS has no pseudo-terminals. mods/startup runs it in group 5,
// one below the system's programs and files (group 4): it, and every
// command, may read them but not change them. The host key is etc/sshd_key
// (OpenSSH's private key format); without one sshd makes a key for this
// run (group 5 can't save it in etc: put one into the image). One line on the standard output for each command; exits
// with 1 for bad arguments, 2 if it can't listen.
#include "host_key.h"
#include "sessions.h"

#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <libssh/libssh.h>
#include <libssh/server.h>

#include <charconv>
#include <optional>
#include <string_view>

namespace sshd::detail {

// Absolute: the working directory is the environment group's, which the
// commands sshd runs share
constexpr std::string_view HOST_KEY = "/etc/sshd_key";
constexpr std::string_view ALLOWED_KEYS = "/etc/ssh_allow";
constexpr int DEFAULT_PORT = 22;

std::optional<int> port_of(const std::string_view text)
{
	int value{};
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
	if (text.empty() || error != std::errc{} || end != text.data() + text.size() || value <= 0 || value > 65535) {
		return std::nullopt;
	}
	return value;
}

} // namespace sshd::detail

int main()
{
	namespace detail = sshd::detail;
	const auto arguments = qos::runtime::arguments();
	const auto port = arguments.size() == 0 ? std::optional<int>{detail::DEFAULT_PORT} : detail::port_of(arguments[0]);
	if (arguments.size() > 1 || !port) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: sshd [PORT]");
		return 1;
	}
	ssh_init();
	const auto key = sshd::host_key::load_or_make(detail::HOST_KEY);
	if (key == nullptr) {
		qos::runtime::println(qos::runtime::stream::err(), "sshd: no host key");
		return 2;
	}
	ssh_bind bind = ssh_bind_new();
	int bind_port = *port;
	ssh_bind_options_set(bind, SSH_BIND_OPTIONS_BINDADDR, "0.0.0.0");
	ssh_bind_options_set(bind, SSH_BIND_OPTIONS_BINDPORT, &bind_port);
	ssh_bind_options_set(bind, SSH_BIND_OPTIONS_IMPORT_KEY, key);
	if (ssh_bind_listen(bind) < 0) {
		qos::runtime::println(qos::runtime::stream::err(), "sshd: can't listen on port {}: {}", *port, ssh_get_error(bind));
		return 2;
	}
	for (;;) {
		ssh_session session = ssh_new();
		if (ssh_bind_accept(bind, session) == SSH_OK) {
			sshd::sessions::serve(session, detail::ALLOWED_KEYS);
			ssh_disconnect(session);
		}
		ssh_free(session);
	}
}
