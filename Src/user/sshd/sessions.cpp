#include "sessions.h"
#include "authorized_keys.h"
#include "commands.h"
#include "logins.h"
#include "relay.h"
#include "sftp_handles.h"

#include "qos/runtime/print.h"

#include <libssh/callbacks.h>
#include <libssh/server.h>
#include <libssh/sftp.h>
#include <libssh/sftpserver.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace sshd::sessions::detail {

constexpr int POLL_MILLISECONDS = 1000;
constexpr int POLLS_TO_LOG_IN = 60;	// about seconds
constexpr int POLLS_TO_LEAVE = 5;	// at the end, before it is cut off
constexpr int POLLS_TO_ASK = 300;	// for a command or a login, once logged in

// What the callbacks learn, for the loop in serve() to act on
struct Session {
	ssh_session ssh = nullptr;
	ssh_event event = nullptr;
	std::string_view allowed_keys;
	std::string user;		// once logged in
	ssh_channel channel = nullptr;	// the one session channel
	std::optional<std::string> command;	// an exec request not carried out yet
	bool wants_shell = false;	// a shell request not answered yet
	std::optional<logins::Window> window;	// the client asked for a terminal
	sftp_session sftp = nullptr;	// the subsystem "sftp" (scp, sftp), served by libssh
	bool has_sftp_data = false;	// it got some since the loop last looked
	sftp_handles::OpenedFiles sftp_files;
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
	of(userdata).window = logins::Window{kind, {size_of(columns, 80), size_of(rows, 24)}, false};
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

// The length of the whole SFTP packet (a big-endian length, then that many
// bytes) at the start of data; 0 if only a piece of one is there
std::uint32_t whole_packet_length(const std::span<const std::uint8_t> data)
{
	constexpr std::uint32_t LENGTH_BYTES = 4;
	if (data.size() < LENGTH_BYTES) {
		return 0;
	}
	const std::uint32_t packet = std::uint32_t{data[0]} << 24 | std::uint32_t{data[1]} << 16
		| std::uint32_t{data[2]} << 8 | data[3];
	return packet > data.size() - LENGTH_BYTES ? 0 : LENGTH_BYTES + packet;
}

// From the subsystem "sftp" on, the channel's data goes to libssh's SFTP
// server, which carries out each request with the POSIX calls (libposix),
// one whole packet at a time (sshd::sftp_handles). Only whole packets:
// given a piece of one at the end, libssh's callback fails after it carried
// out the others, and gets them all again (what a data callback doesn't
// take stays for the next call).
int on_sftp_data(const ssh_session ssh, const ssh_channel channel, void *data, const std::uint32_t length, int,
	void *userdata)
{
	auto &session = of(userdata);
	session.has_sftp_data = true;
	const std::span<std::uint8_t> bytes{static_cast<std::uint8_t *>(data), length};
	std::uint32_t taken = 0;
	for (std::uint32_t packet; (packet = whole_packet_length(bytes.subspan(taken))) != 0; taken += packet) {
		const int result = session.sftp_files.serve(ssh, channel, bytes.subspan(taken, packet), session.sftp);
		if (result < 0) {
			return result;
		}
	}
	return static_cast<int>(taken);
}

int on_subsystem(const ssh_session ssh, const ssh_channel channel, const char *name, void *userdata)
{
	auto &session = of(userdata);
	if (session.command || session.wants_shell
		|| sftp_channel_default_subsystem_request(ssh, channel, name, &session.sftp) != SSH_OK) {
		return SSH_ERROR;
	}
	session.channel_callbacks.channel_data_function = on_sftp_data;
	qos::runtime::println("sshd: {}: sftp", session.user);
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
	const auto command = session.command.value_or("");
	const bool is_login = !session.command && session.window;
	if (is_login) {
		qos::runtime::println("sshd: {} logged in", session.user);
	}
	const auto status = is_login ? logins::run(client, *session.window) : commands::run(client, command);
	qos::runtime::println("sshd: {}: {} -> {}", session.user, is_login ? "logged out" : command.empty() ? "sh" : command, status);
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
	for (int polls = 0; ssh_is_connected(ssh) != 0; ++polls) {
		if (polls >= (session.user.empty() ? detail::POLLS_TO_LOG_IN : detail::POLLS_TO_ASK)
			|| ssh_event_dopoll(event, detail::POLL_MILLISECONDS) == SSH_ERROR) {
			break;
		}
		if (session.sftp != nullptr) {
			if (ssh_channel_is_open(session.channel) == 0 || ssh_channel_is_eof(session.channel) != 0) {
				qos::runtime::println("sshd: {}: sftp ended", session.user);
				detail::finish(session.channel, 0);
				detail::let_leave(session);
				break;
			}
			// a transfer is no idle client
			if (session.has_sftp_data) {
				session.has_sftp_data = false;
				polls = 0;
			}
			continue;
		}
		if (session.command || session.wants_shell) {
			detail::answer(session);
			detail::let_leave(session);
			break;
		}
	}
	ssh_event_remove_session(event, ssh);
	ssh_event_free(event);
	sftp_server_free(session.sftp);
	if (session.channel != nullptr) {
		ssh_channel_free(session.channel);
	}
}

} // namespace sshd::sessions
