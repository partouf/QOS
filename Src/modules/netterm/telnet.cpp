// The telnet protocol, server side (see telnet.h)
#include "telnet.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace netterm::telnet::detail {

constexpr char CR = '\r';
constexpr char LF = '\n';
constexpr char NUL = '\0';

std::uint8_t byte_of(const char c)
{
	return static_cast<std::uint8_t>(c);
}

void append_command(std::string &to, const std::uint8_t verb, const std::uint8_t option)
{
	to += static_cast<char>(IAC);
	to += static_cast<char>(verb);
	to += static_cast<char>(option);
}

} // namespace netterm::telnet::detail

namespace netterm::telnet {

Received Session::receive(const std::span<const char> bytes)
{
	Received received;
	for (const char byte : bytes) {
		take(byte, received);
	}
	return received;
}

void Session::end_line(Received &received)
{
	received.lines += line_;
	received.lines += detail::LF;
	line_.clear();
}

void Session::take(const char byte, Received &received)
{
	namespace detail = netterm::telnet::detail;
	const auto value = detail::byte_of(byte);
	switch (state_) {
	case State::CARRIAGE_RETURN:
		state_ = State::DATA;
		if (byte == detail::LF || byte == detail::NUL) {
			return;	// the rest of "\r\n" or "\r\0"
		}
		[[fallthrough]];
	case State::DATA:
		if (value == IAC) {
			state_ = State::COMMAND;
		} else if (byte == detail::CR) {
			end_line(received);
			state_ = State::CARRIAGE_RETURN;
		} else if (byte == detail::LF) {
			end_line(received);
		} else {
			line_ += byte;
			if (line_.size() >= MAX_LINE) {
				end_line(received);
			}
		}
		return;
	case State::COMMAND:
		state_ = State::DATA;
		if (value == IAC) {
			line_ += byte;	// IAC IAC: the byte 0xFF
		} else if (value == WILL || value == WONT || value == DO || value == DONT) {
			verb_ = value;
			state_ = State::OPTION;
		} else if (value == SB) {
			state_ = State::SUBNEGOTIATION;
		} else if (value == IP) {
			received.has_interrupt = true;
		} else if (value == EC) {
			if (!line_.empty()) {
				line_.pop_back();
			}
		} else if (value == EL) {
			line_.clear();
		}
		return;	// DM, NOP, GA, AYT and the rest: taken out
	case State::OPTION:
		state_ = State::DATA;
		if (verb_ == WILL) {
			detail::append_command(received.answer, DONT, value);
		} else if (verb_ == DO) {
			detail::append_command(received.answer, WONT, value);
		}
		return;	// WONT and DONT agree already: no answer
	case State::SUBNEGOTIATION:
		if (value == IAC) {
			state_ = State::SUBNEGOTIATION_COMMAND;
		}
		return;
	case State::SUBNEGOTIATION_COMMAND:
		state_ = value == SE ? State::DATA : State::SUBNEGOTIATION;
		return;
	}
}

std::string encode(const std::string_view text)
{
	namespace detail = netterm::telnet::detail;
	std::string encoded;
	encoded.reserve(text.size() + text.size() / 8);
	for (std::size_t i = 0; i < text.size(); ++i) {
		const char c = text[i];
		if (c == detail::LF) {
			encoded += "\r\n";
		} else if (c == detail::CR) {
			if (i + 1 < text.size() && text[i + 1] == detail::LF) {
				encoded += "\r\n";
				++i;
			} else {
				encoded += detail::CR;
				encoded += detail::NUL;
			}
		} else if (detail::byte_of(c) == IAC) {
			encoded += static_cast<char>(IAC);
			encoded += static_cast<char>(IAC);
		} else {
			encoded += c;
		}
	}
	return encoded;
}

} // namespace netterm::telnet
