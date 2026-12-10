#include "sessions.h"
#include "authorized_keys.h"
#include "commands.h"

#include "qos/runtime/print.h"

#include <libssh/callbacks.h>
#include <libssh/server.h>

#include <cstdint>
#include <optional>
#include <string>

namespace sshd::sessions::detail {

constexpr int POLL_MILLISECONDS = 1000;
constexpr int IDLE_POLLS = 300;	// a client quiet this many polls (seconds) is let go

// What the callbacks learn, for the loop in serve() to act on
struct Session {
	ssh_session ssh = nullptr;
	ssh_event event = nullptr;
	std::string_view allowed_keys;
	std::string user;		// once logged in
	ssh_channel channel = nullptr;	// the one session channel
	std::optional<std::string> command;	// an exec request not carried out yet
	bool wants_shell = false;	// a shell request not answered yet
	bool is_active = false;		// something happened since the last poll
	ssh_channel_callbacks_struct channel_callbacks{};
};

Session &of(void *userdata)
{
	return *static_cast<Session *>(userdata);
}

// A public key offered ("would this one do?", SSH_PUBLICKEY_STATE_NONE) or
// signed with (VALID): accepted if it is in the allowed keys
int on_public_key(ssh_session, const char *user, ssh_key key, const char signature_state, void *userdata)
{
	auto &session = of(userdata);
	session.is_active = true;
	if (!authorized_keys::contains(session.allowed_keys, key)) {
		return SSH_AUTH_DENIED;
	}
	if (signature_state == SSH_PUBLICKEY_STATE_NONE) {
		return SSH_AUTH_SUCCESS;
	}
	if (signature_state == SSH_PUBLICKEY_STATE_VALID) {
		session.user = user;
		return SSH_AUTH_SUCCESS;
	}
	return SSH_AUTH_DENIED;
}

int on_exec(ssh_session, ssh_channel, const char *command, void *userdata)
{
	auto &session = of(userdata);
	session.is_active = true;
	session.command = command;
	return 0;
}

int on_shell(ssh_session, ssh_channel, void *userdata)
{
	auto &session = of(userdata);
	session.is_active = true;
	session.wants_shell = true;
	return 0;
}

// Accepted and not used (QOS has no pseudo-terminals); the client then asks for a shell or a command
int on_pty(ssh_session, ssh_channel, const char *, int, int, int, int, void *userdata)
{
	of(userdata).is_active = true;
	return 0;
}

int on_env(ssh_session, ssh_channel, const char *, const char *, void *userdata)
{
	of(userdata).is_active = true;
	return 0;
}

// A session channel, once logged in (one per connection); nullptr refuses it
ssh_channel on_channel_open(const ssh_session ssh, void *userdata)
{
	auto &session = of(userdata);
	session.is_active = true;
	if (session.user.empty() || session.channel != nullptr) {
		return nullptr;
	}
	session.channel = ssh_channel_new(ssh);
	if (session.channel == nullptr) {
		return nullptr;
	}
	auto &callbacks = session.channel_callbacks;
	callbacks.userdata = &session;
	callbacks.channel_exec_request_function = on_exec;
	callbacks.channel_shell_request_function = on_shell;
	callbacks.channel_pty_request_function = on_pty;
	callbacks.channel_env_request_function = on_env;
	ssh_callbacks_init(&callbacks);
	ssh_set_channel_callbacks(session.channel, &callbacks);
	return session.channel;
}

void write_all(const ssh_channel channel, const std::string_view text, const bool is_error)
{
	std::size_t at = 0;
	while (at < text.size()) {
		const auto piece = static_cast<std::uint32_t>(text.size() - at);
		const int written = is_error ? ssh_channel_write_stderr(channel, text.data() + at, piece)
					     : ssh_channel_write(channel, text.data() + at, piece);
		if (written <= 0) {
			return;
		}
		at += static_cast<std::size_t>(written);
	}
}

// The channel ended with status: its end of the data, then closed
void finish(const ssh_channel channel, const std::uint32_t status)
{
	ssh_channel_request_send_exit_status(channel, static_cast<int>(status));
	ssh_channel_send_eof(channel);
	ssh_channel_close(channel);
}

void answer(Session &session)
{
	const auto command = std::move(*session.command);
	session.command.reset();
	// while it runs, the client's packets are taken in, to see it go
	const auto is_abandoned = [&session] {
		static_cast<void>(ssh_event_dopoll(session.event, 0));
		return ssh_is_connected(session.ssh) == 0 || ssh_channel_is_closed(session.channel) != 0;
	};
	const auto result = commands::run(command, is_abandoned);
	qos::runtime::println("sshd: {}: {} -> {}", session.user, command, result.status);
	write_all(session.channel, result.out, false);
	write_all(session.channel, result.err, true);
	finish(session.channel, result.status);
}

void refuse_shell(Session &session)
{
	session.wants_shell = false;
	write_all(session.channel, "sshd: no interactive logins yet (QOS has no pseudo-terminals): use ssh HOST COMMAND\r\n", true);
	finish(session.channel, 1);
}

} // namespace sshd::sessions::detail

namespace sshd::sessions {

void serve(const ssh_session ssh, const std::string_view allowed_keys)
{
	detail::Session session;
	session.allowed_keys = allowed_keys;
	ssh_server_callbacks_struct callbacks{};
	callbacks.userdata = &session;
	callbacks.auth_pubkey_function = detail::on_public_key;
	callbacks.channel_open_request_session_function = detail::on_channel_open;
	ssh_callbacks_init(&callbacks);
	ssh_set_server_callbacks(ssh, &callbacks);
	ssh_set_auth_methods(ssh, SSH_AUTH_METHOD_PUBLICKEY);
	if (ssh_handle_key_exchange(ssh) != SSH_OK) {
		qos::runtime::println("sshd: key exchange failed: {}", ssh_get_error(ssh));
		return;
	}
	ssh_event event = ssh_event_new();
	ssh_event_add_session(event, ssh);
	session.ssh = ssh;
	session.event = event;
	int idle_polls = 0;
	while (ssh_is_connected(ssh) != 0 && idle_polls < detail::IDLE_POLLS) {
		session.is_active = false;
		if (ssh_event_dopoll(event, detail::POLL_MILLISECONDS) == SSH_ERROR) {
			break;
		}
		if (session.command) {
			detail::answer(session);
		} else if (session.wants_shell) {
			detail::refuse_shell(session);
		}
		idle_polls = session.is_active ? 0 : idle_polls + 1;
	}
	ssh_event_remove_session(event, ssh);
	ssh_event_free(event);
	if (session.channel != nullptr) {
		ssh_channel_free(session.channel);
	}
}

} // namespace sshd::sessions
