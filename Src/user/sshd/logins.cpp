#include "logins.h"
#include "relay.h"
#include "starting.h"

#include "qos/modules/userenv.h"
#include "qos/runtime/programs.h"

#include <cstddef>
#include <expected>
#include <span>
#include <string_view>

extern "C" char **environ;

namespace sshd::logins::detail {

constexpr std::string_view SHELL = "bin/sh";
constexpr std::uint32_t NOT_STARTED = 127;
constexpr std::uint32_t REST = 100;	// microseconds
constexpr char END = 0x04;	// Ctrl+D

// This program's variables, but the client's kind of terminal
std::string variables_for(const Window &window)
{
	constexpr std::string_view KIND = "TERM=";
	std::string variables;
	for (char **variable = environ; variable != nullptr && *variable != nullptr; ++variable) {
		if (!std::string_view{*variable}.starts_with(KIND)) {
			variables += *variable;
			variables += '\0';
		}
	}
	variables += KIND;
	variables += window.kind;
	variables += '\0';
	return variables;
}

std::expected<std::uint32_t, std::string_view> start(const Window &window, const channels::Terminal terminal)
{
	const starting::Hold hold;
	if (!userenv::offer(variables_for(window), "/")) {
		return std::unexpected{"no environment for it"};
	}
	const auto started = qos::runtime::run(SHELL, {}, qos::run::Sharing::ALLOWED,
		{.terminal = static_cast<std::uint32_t>(terminal)});
	if (!started) {
		userenv::withdraw();
		return std::unexpected{qos::runtime::describe(started.error())};
	}
	while (userenv::is_offered()) {	// its runtime takes it first thing
		if (qos::runtime::status(*started).status != qos::run::Status::RUNNING) {
			userenv::withdraw();
			break;
		}
		qos::runtime::rest(REST);
	}
	return *started;
}

// What is written there, to the client; whether there was any
bool send_output(const ssh_channel channel, const channels::Terminal terminal)
{
	char buffer[4096];
	const auto count = channels::take_remote(terminal, buffer);
	return count != 0 && relay::send(channel, {buffer, count}, false);
}

} // namespace sshd::logins::detail

namespace sshd::logins {

std::uint32_t run(relay::Client &client, Window &window)
{
	const auto channel = client.channel;
	const auto refuse = [channel](const std::string_view why) {
		relay::send(channel, std::string{"sshd: can't start bin/sh: "} + std::string{why} + "\r\n", true);
		return detail::NOT_STARTED;
	};
	window.has_changed = false;
	const auto terminal = channels::open_remote(window.size.columns, window.size.rows);
	if (terminal == channels::NOT_A_TERMINAL) {
		return refuse("every terminal is in use");
	}
	const auto shell = detail::start(window, terminal);
	if (!shell) {
		channels::close_remote(terminal);
		return refuse(shell.error());
	}
	relay::Pace pace;
	std::string typed;	// and not taken yet
	auto now = qos::runtime::status(*shell);
	while (now.status == qos::run::Status::RUNNING) {
		if (!relay::look(client, pace.milliseconds())) {
			static_cast<void>(qos::runtime::end(*shell));
			break;
		}
		if (window.has_changed) {
			window.has_changed = false;
			channels::resize_remote(terminal, window.size.columns, window.size.rows);
		}
		bool has_moved = typed.empty() && relay::receive(channel, typed);
		if (!typed.empty()) {
			typed.erase(0, channels::type_remote(terminal, typed));
		}
		has_moved = detail::send_output(channel, terminal) || has_moved;
		if (!has_moved && typed.empty() && ssh_channel_is_eof(channel) != 0) {
			typed = detail::END;	// nothing is typed any more: what that is at a terminal
		}
		pace.note(has_moved);
		if (!has_moved) {
			now = qos::runtime::status(*shell);
		}
	}
	while (detail::send_output(channel, terminal)) {	// its last words
	}
	channels::close_remote(terminal);
	return now.status == qos::run::Status::ENDED ? now.exit_code : detail::NOT_STARTED;
}

} // namespace sshd::logins
