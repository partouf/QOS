// The escape sequence parser (escape_sequences.h). After ESC: '[' begins a
// control sequence (CSI); any other byte ends a two-byte sequence (ESC 7,
// ESC M, ...: ignored). In a CSI: digits and ';' are parameters, '?' (or
// another of 0x3C..0x3F) marks a private one, 0x20..0x2F are
// intermediates (ignored), and a byte 0x40..0x7E ends it. A missing
// parameter is 0; the cursor moves treat 0 as 1, as terminals do.
#include "escape_sequences.h"

#include <cstdint>

namespace channels::escape_sequences {

namespace detail {

constexpr char ESCAPE = '\x1b';

std::uint32_t at_least_one(const std::uint32_t value)
{
	return value == 0 ? 1 : value;
}

} // namespace detail

Action Parser::feed(const char byte)
{
	switch (state_) {
	case State::TEXT:
		if (byte == detail::ESCAPE) {
			state_ = State::ESCAPE;
			return Action{};
		}
		return Action{.kind = Kind::TEXT, .character = byte};
	case State::ESCAPE:
		if (byte == '[') {
			state_ = State::CONTROL;
			parameters_[0] = parameters_[1] = 0;
			count_ = 0;
			is_private_ = false;
			return Action{};
		}
		state_ = State::TEXT;
		return Action{.kind = Kind::IGNORED};
	case State::CONTROL: {
		const auto value = static_cast<unsigned char>(byte);
		if (byte >= '0' && byte <= '9') {
			count_ = count_ == 0 ? 1 : count_;
			if (count_ <= MAX_PARAMETERS) {
				auto &parameter = parameters_[count_ - 1];
				parameter = parameter * 10 + static_cast<std::uint32_t>(byte - '0');
				parameter = parameter > MAX_VALUE ? MAX_VALUE : parameter;
			}
			return Action{};
		}
		if (byte == ';') {
			count_ = (count_ == 0 ? 1 : count_) + 1;
			return Action{};
		}
		if (value >= 0x3C && value <= 0x3F) {
			is_private_ = true;
			return Action{};
		}
		if (value >= 0x20 && value <= 0x2F) {
			return Action{};	// an intermediate byte
		}
		state_ = State::TEXT;
		if (value >= 0x40 && value <= 0x7E) {
			return finish(byte);
		}
		return Action{.kind = Kind::IGNORED};	// not a sequence after all
	}
	}
	return Action{};
}

Action Parser::finish(const char final_byte)
{
	const auto first = parameters_[0];
	if (is_private_) {
		if (count_ == 1 && first == CURSOR_MODE && (final_byte == 'l' || final_byte == 'h')) {
			return Action{.kind = final_byte == 'l' ? Kind::CURSOR_HIDE : Kind::CURSOR_SHOW};
		}
		return Action{.kind = Kind::IGNORED};	// other modes
	}
	const auto second = parameters_[1];
	switch (final_byte) {
	case 'A': return Action{.kind = Kind::CURSOR_UP, .first = detail::at_least_one(first)};
	case 'B': return Action{.kind = Kind::CURSOR_DOWN, .first = detail::at_least_one(first)};
	case 'C': return Action{.kind = Kind::CURSOR_FORWARD, .first = detail::at_least_one(first)};
	case 'D': return Action{.kind = Kind::CURSOR_BACK, .first = detail::at_least_one(first)};
	case 'H':
	case 'f':
		return Action{.kind = Kind::CURSOR_POSITION, .first = detail::at_least_one(first),
			.second = detail::at_least_one(second)};
	case 'K': return Action{.kind = Kind::ERASE_IN_LINE, .first = first};
	case 'J': return Action{.kind = Kind::ERASE_IN_DISPLAY, .first = first};
	default: return Action{.kind = Kind::IGNORED};	// colours (m) and the rest
	}
}

} // namespace channels::escape_sequences
