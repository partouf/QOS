// sshd [PORT]: an SSH server (libssh, the port; Src/user/sshd), on PORT
// (default 22), for good. Each client has a thread; it logs in as a user with
// one of the public keys in /users/NAME.pub (sudokey --ssh) and runs a command
// with the user's shell ("ssh NAME@HOST 'ls etc'": its input, output, errors
// and exit status are the client's), or that shell on a terminal of its own.
// These run as the user: sbin/sudod checks the login's signature and starts
// them (Docs/Sudo.md), for mods/startup runs sshd itself with clearance 5.
// The host key is etc/sshd_key (OpenSSH's private key format); without one
// sshd makes a key for this run (clearance 5 can't save it in etc: put one
// into the image). Exits with 1 for bad arguments, 2 if it can't listen.
// sshd --sftp: what sudod starts for scp and sftp (sftp_server.h).
#include "host_key.h"
#include "sessions.h"
#include "sftp_server.h"

#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include "qos/modules/threads.h"

#include <libssh/libssh.h>
#include <libssh/server.h>
#include <pthread.h>

#include <atomic>
#include <charconv>
#include <cstddef>
#include <optional>
#include <string_view>

namespace sshd::detail {

// Absolute: the working directory is the environment group's, which the
// commands sshd runs share
constexpr std::string_view HOST_KEY = "/etc/sshd_key";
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

// Each may have a terminal, of which there are 8
constexpr int MOST_CLIENTS = 6;
constinit std::atomic<int> clients = 0;

void serve(const ssh_session session)
{
	sessions::serve(session);
	ssh_disconnect(session);
	ssh_free(session);
}

void *serve_in_thread(void *session)
{
	serve(static_cast<ssh_session>(session));
	--clients;
	return nullptr;
}

// A thread for session, on this one's core: there only one runs at a time
// and another only goes on when that rests (Docs/Cooperative.md), which the
// port of OpenSSL, built without threads, needs. False if it can't have one.
bool start_thread(const ssh_session session)
{
	constexpr std::size_t STACK = 256 * 1024;
	pthread_attr_t attributes;
	pthread_attr_init(&attributes);
	pthread_attr_setstacksize(&attributes, STACK);
	pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
	pthread_attr_setplacement_np(&attributes, static_cast<unsigned int>(threads::Work::LIGHT),
		static_cast<unsigned int>(threads::SharedMemory::OFTEN), static_cast<unsigned int>(threads::IfUnmet::FAIL));
	pthread_t thread;
	++clients;
	const bool is_started = pthread_create(&thread, &attributes, &serve_in_thread, session) == 0;
	clients -= is_started ? 0 : 1;
	pthread_attr_destroy(&attributes);
	return is_started;
}

} // namespace sshd::detail

int main()
{
	namespace detail = sshd::detail;
	const auto arguments = qos::runtime::arguments();
	if (arguments.size() == 1 && arguments[0] == "--sftp") {
		return sshd::sftp_server::run();
	}
	const auto port = arguments.size() == 0 ? std::optional<int>{detail::DEFAULT_PORT} : detail::port_of(arguments[0]);
	if (arguments.size() > 1 || !port) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: sshd [PORT] | sshd --sftp");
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
		if (ssh_bind_accept(bind, session) != SSH_OK) {
			ssh_free(session);
		} else if (detail::clients >= detail::MOST_CLIENTS) {
			qos::runtime::println("sshd: {} clients already: another refused", detail::MOST_CLIENTS);
			ssh_silent_disconnect(session);
			ssh_free(session);
		} else if (!detail::start_thread(session)) {	// this core isn't a shared one, or no room: one at a time, then
			detail::serve(session);
		}
	}
}
