#include "sessions.h"
#include "authorized_keys.h"
#include "relay.h"
#include "signed_logins.h"
#include "user_programs.h"

#include "qos/runtime/print.h"

#include <libssh/callbacks.h>
#include <libssh/server.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace sshd::sessions::detail {

constexpr int POLL_MILLISECONDS = 1000;
constexpr int POLLS_TO_LOG_IN = 60;	// about seconds
constexpr int POLLS_TO_LEAVE = 5;	// at the end, before it is cut off
constexpr int POLLS_TO_ASK = 300;	// for a command or a login, once logged in

// What the callbacks learn, for the loop in serve() to act on
struct Session {
	ssh_session ssh = nullptr;
	ssh_event event = nullptr;
	std::string user;		// once logged in
	signed_logins::Signed proof;	// and how that is known
	ssh_channel channel = nullptr;	// the one session channel
	std::optional<std::string> command;	// an exec request not carried out yet
	bool wants_shell = false;	// a shell request not answered yet
	bool wants_sftp = false;	// the subsystem (scp, sftp)
	std::optional<user_programs::Window> window;	// the client asked for a terminal
	ssh_channel_callbacks_struct channel_callbacks{};
};

Session &of(void *userdata)
{
	return *static_cast<Session *>(userdata);
}

// A public key offered ("would this one do?", SSH_PUBLICKEY_STATE_NONE) or
// signed with (VALID): accepted if it is one of the user's. sbin/sudod checks
// all of it again before it starts anything
int on_public_key(const ssh_session ssh, const char *user, ssh_key key, const char signature_state, void *userdata)
{
	auto &session = of(userdata);
	const std::string name{user};
	if (name.contains('/') || !authorized_keys::contains("/users/" + name + ".pub", key)) {
		return SSH_AUTH_DENIED;
	}
	if (signature_state == SSH_PUBLICKEY_STATE_NONE) {
		return SSH_AUTH_SUCCESS;
	}
	auto proof = signed_logins::take(ssh);
	if (signature_state == SSH_PUBLICKEY_STATE_VALID && proof) {
		session.user = name;
		session.proof = std::move(*proof);
		return SSH_AUTH_SUCCESS;
	}
	return SSH_AUTH_DENIED;
}

int on_exec(ssh_session, ssh_channel, const char *command, void *userdata)
{
	auto &session = of(userdata);
	session.command = command;
	return 0;
}

int on_shell(ssh_session, ssh_channel, void *userdata)
{
	auto &session = of(userdata);
	session.wants_shell = true;
	return 0;
}

int on_pty(ssh_session, ssh_channel, const char *kind, const int columns, const int rows, int, int, void *userdata)
{
	const auto size_of = [](const int given, const std::uint32_t usual) {
		return given > 0 ? static_cast<std::uint32_t>(given) : usual;
	};
	of(userdata).window = user_programs::Window{kind, {size_of(columns, 80), size_of(rows, 24)}, false};
	return 0;
}

int on_window_change(ssh_session, ssh_channel, const int columns, const int rows, int, int, void *userdata)
{
	if (auto &window = of(userdata).window; window && columns > 0 && rows > 0) {
		window->size = {static_cast<std::uint32_t>(columns), static_cast<std::uint32_t>(rows)};
		window->has_changed = true;
	}
	return 0;
}

// Accepted and not used: the commands' environment is sshd's
int on_env(ssh_session, ssh_channel, const char *, const char *, void *)
{
	return 0;
}

int on_subsystem(ssh_session, ssh_channel, const char *name, void *userdata)
{
	auto &session = of(userdata);
	if (session.command || session.wants_shell || std::string_view{name} != "sftp") {
		return SSH_ERROR;
	}
	session.wants_sftp = true;
	return SSH_OK;
}

// A session channel, once logged in (one per connection); nullptr refuses it
ssh_channel on_channel_open(const ssh_session ssh, void *userdata)
{
	auto &session = of(userdata);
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
	callbacks.channel_pty_window_change_function = on_window_change;
	callbacks.channel_env_request_function = on_env;
	callbacks.channel_subsystem_request_function = on_subsystem;
	ssh_callbacks_init(&callbacks);
	ssh_set_channel_callbacks(session.channel, &callbacks);
	return session.channel;
}

// The channel ended with status: its end of the data, then closed
void finish(const ssh_channel channel, const std::uint32_t status)
{
	ssh_channel_request_send_exit_status(channel, static_cast<int>(status));
	ssh_channel_send_eof(channel);
	ssh_channel_close(channel);
}

// What the client asked for, until that ends
void answer(Session &session)
{
	relay::Client client{session.event, session.ssh, session.channel};
	using Program = sudo::protocol::SshLogin::Program;
	sudo::protocol::SshLogin login;
	login.signed_text = session.proof.text;
	login.signature = session.proof.signature;
	login.program = session.wants_sftp ? Program::SFTP : session.command && !session.command->empty() ? Program::COMMAND : Program::SHELL;
	login.command = session.command.value_or("");
	if (login.program != Program::SHELL) {
		session.window.reset();	// a command gets its streams as they are, no terminal
	}
	const std::string what = session.wants_sftp ? "sftp" : session.window ? "logged in" : login.command.empty() ? "shell" : login.command;
	qos::runtime::println("sshd: {}: {}", session.user, what);
	const auto status = user_programs::run(client, std::move(login), session.window);
	qos::runtime::println("sshd: {}: {} -> {}", session.user, what, status);
	finish(session.channel, status);
}

// One channel, one request: the client leaves now
void let_leave(const Session &session)
{
	for (int goodbyes = 0; goodbyes < POLLS_TO_LEAVE && ssh_is_connected(session.ssh) != 0
			&& ssh_event_dopoll(session.event, POLL_MILLISECONDS) != SSH_ERROR; ++goodbyes) {
	}
}

} // namespace sshd::sessions::detail

namespace sshd::sessions {

void serve(const ssh_session ssh)
{
	detail::Session session;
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
	for (int polls = 0; ssh_is_connected(ssh) != 0; ++polls) {
		if (polls >= (session.user.empty() ? detail::POLLS_TO_LOG_IN : detail::POLLS_TO_ASK)
			|| ssh_event_dopoll(event, detail::POLL_MILLISECONDS) == SSH_ERROR) {
			break;
		}
		if (session.command || session.wants_shell || session.wants_sftp) {
			detail::answer(session);
			detail::let_leave(session);
			break;
		}
	}
	ssh_event_remove_session(event, ssh);
	ssh_event_free(event);
	if (session.channel != nullptr) {
		ssh_channel_free(session.channel);
	}
}

} // namespace sshd::sessions
