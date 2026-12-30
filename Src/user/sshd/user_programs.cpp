#include "user_programs.h"

#include "../sudod/client.h"

#include <algorithm>
#include <string_view>
#include <vector>

namespace sshd::user_programs::detail {

using Kind = sudo::protocol::Kind;

constexpr std::uint32_t NOT_STARTED = 127;
constexpr std::uint32_t PIECE = 4096;	// about what the client's input is taken in at a time
constexpr char END = 0x04;	// Ctrl+D
constexpr std::uint32_t END_AGAIN = 50;	// milliseconds

// A remote terminal for the client's window, closed at the end
class Terminal {
public:
	explicit Terminal(const std::optional<Window> &window)
		: number_{window ? channels::open_remote(window->size.columns, window->size.rows) : channels::NOT_A_TERMINAL} {}
	~Terminal()
	{
		if (is_open()) {
			channels::close_remote(number_);
		}
	}
	Terminal(const Terminal &) = delete;
	Terminal &operator=(const Terminal &) = delete;

	bool is_open() const { return number_ != channels::NOT_A_TERMINAL; }
	channels::Terminal number() const { return number_; }

	// What is written there, to the client; whether there was any
	bool send_output(const ssh_channel channel) const
	{
		char buffer[PIECE];
		const auto count = is_open() ? channels::take_remote(number_, buffer) : 0;
		return count != 0 && relay::send(channel, {buffer, count}, false);
	}

	// What the client typed, to the terminal; typed: what it didn't take yet
	bool take_input(const ssh_channel channel, std::string &typed) const
	{
		const bool has_moved = typed.empty() && relay::receive(channel, typed);
		if (!has_moved && typed.empty() && ssh_channel_is_eof(channel) != 0) {
			typed = END;	// nothing is typed any more: what that is at a terminal
		}
		if (!typed.empty()) {
			typed.erase(0, channels::type_remote(number_, typed));
		}
		return has_moved;
	}

	// Output there, and room for what is typed
	sockets::WaitFor waits_for(const std::string_view typed) const
	{
		return {sockets::Kind::REMOTE_TERMINAL, static_cast<std::uint32_t>(number_),
			sockets::READABLE | (typed.empty() ? 0 : sockets::WRITABLE), 0};
	}

private:
	channels::Terminal number_;
};

// The client's input for a program without a terminal
class Input {
public:
	bool pass(const ssh_channel channel, sudod::client::Connection &sudod)
	{
		std::string bytes;
		if (ahead_ + PIECE <= sudo::protocol::INPUT_AHEAD && relay::receive(channel, bytes)) {
			ahead_ += static_cast<std::uint32_t>(bytes.size());
			sudod.queue(Kind::INPUT, bytes);
			return true;
		}
		if (!is_ended_ && ssh_channel_is_eof(channel) != 0 && ssh_channel_poll(channel, 0) <= 0) {
			sudod.queue(Kind::INPUT_END, {});
			is_ended_ = true;
		}
		return false;
	}
	void note_taken(const std::uint32_t bytes) { ahead_ -= std::min(bytes, ahead_); }

private:
	std::uint32_t ahead_ = 0;	// sent, and not taken by the program yet
	bool is_ended_ = false;
};

std::uint32_t refuse(const ssh_channel channel, const std::string_view why)
{
	relay::send(channel, "sshd: " + std::string{why} + "\r\n", true);
	return NOT_STARTED;
}

} // namespace sshd::user_programs::detail

namespace sshd::user_programs {

std::uint32_t run(relay::Client &client, sudo::protocol::SshLogin login, std::optional<Window> &window)
{
	const auto channel = client.channel;
	const detail::Terminal terminal{window};
	if (window && !terminal.is_open()) {
		return detail::refuse(channel, "every terminal is in use");
	}
	if (window) {
		login.terminal = static_cast<std::uint32_t>(terminal.number());
		login.terminal_kind = window->kind;
		window->has_changed = false;
	}
	sudod::client::Connection sudod;
	if (!sudod.is_open()) {
		return detail::refuse(channel, "sbin/sudod doesn't run");
	}
	sudod.queue(detail::Kind::SSH_LOGIN, sudo::protocol::encode(login));
	detail::Input input;
	std::string typed;
	bool is_started = false;
	for (;;) {
		if (!relay::look(client)) {
			return detail::NOT_STARTED;
		}
		const bool is_there = sudod.step();
		bool has_moved = false;
		while (const auto frame = sudod.take()) {
			has_moved = true;
			switch (frame->kind) {
			case detail::Kind::STARTED:
				is_started = true;
				break;
			case detail::Kind::OUTPUT:
			case detail::Kind::ERRORS:
				relay::send(channel, frame->payload, frame->kind == detail::Kind::ERRORS);
				break;
			case detail::Kind::TAKEN:
				input.note_taken(sudo::protocol::decode_number(frame->payload).value_or(0));
				break;
			case detail::Kind::EXIT:
				while (terminal.send_output(channel)) {	// its last words
				}
				return sudo::protocol::decode_number(frame->payload).value_or(detail::NOT_STARTED);
			case detail::Kind::REFUSED:
				return detail::refuse(channel, frame->payload);
			case detail::Kind::NOT_STARTED:
				return detail::refuse(channel, std::string_view{frame->payload}.substr(sizeof(std::uint32_t)));
			default:
				break;
			}
		}
		if (!is_there) {
			return detail::refuse(channel, "sbin/sudod ended the connection");
		}
		if (is_started && terminal.is_open()) {
			if (window->has_changed) {
				window->has_changed = false;
				channels::resize_remote(terminal.number(), window->size.columns, window->size.rows);
			}
			has_moved = terminal.take_input(channel, typed) || has_moved;
			has_moved = terminal.send_output(channel) || has_moved;
		} else if (is_started) {
			has_moved = input.pass(channel, sudod) || has_moved;
			static_cast<void>(sudod.step());	// at once; whether it is gone, the next look says
		}
		if (!has_moved) {
			std::vector<sockets::WaitFor> others{sudod.waits_for()};
			if (is_started && terminal.is_open()) {
				others.push_back(terminal.waits_for(typed));
			}
			// the end is typed again now and then: each program there that reads takes one
			const bool types_end = is_started && terminal.is_open() && ssh_channel_is_eof(channel) != 0;
			relay::wait(client, others, types_end ? detail::END_AGAIN : sockets::NO_TIME_LIMIT);
		}
	}
}

} // namespace sshd::user_programs
