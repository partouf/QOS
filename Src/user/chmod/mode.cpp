#include "mode.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace chmod::mode::detail {

constexpr std::uint32_t ALL = 07777;
constexpr std::uint32_t EXECUTE = 0111;
constexpr std::uint32_t SET_USER_AND_GROUP = 06000;
constexpr std::uint32_t SET_GROUP = 02000;
constexpr std::uint32_t STICKY = 01000;
constexpr std::uint32_t NOT_WITHOUT_WHO = 0022;	// "+w" is the owner's only (the usual umask)

std::optional<std::uint32_t> octal(const std::string_view text)
{
	constexpr std::size_t MOST_DIGITS = 4;
	if (text.empty() || text.size() > MOST_DIGITS) {
		return std::nullopt;
	}
	std::uint32_t value = 0;
	for (const char digit : text) {
		if (digit < '0' || digit > '7') {
			return std::nullopt;
		}
		value = value * 8 + static_cast<std::uint32_t>(digit - '0');
	}
	return value;
}

std::optional<Operation> operation_of(const char letter)
{
	switch (letter) {
	case '+': return Operation::ADD;
	case '-': return Operation::REMOVE;
	case '=': return Operation::SET;
	default: return std::nullopt;
	}
}

std::uint32_t who_of(const char letter)
{
	switch (letter) {
	case 'u': return 04700;
	case 'g': return 02070;
	case 'o': return 01007;
	case 'a': return ALL;
	default: return 0;
	}
}

std::uint32_t bits_of(const char letter)
{
	switch (letter) {
	case 'r': return 0444;
	case 'w': return 0222;
	case 'x': return EXECUTE;
	case 's': return SET_USER_AND_GROUP;
	case 't': return STICKY;
	default: return 0;
	}
}

// One clause: who-part, then one or more operations, each with its letters
bool add_clause(const std::string_view clause, std::vector<Action> &actions)
{
	std::size_t at = 0;
	std::uint32_t who = 0;
	for (; at < clause.size() && who_of(clause[at]) != 0; ++at) {
		who |= who_of(clause[at]);
	}
	if (at == clause.size()) {
		return false;
	}
	if (who == 0) {
		who = ALL & ~NOT_WITHOUT_WHO;
	}
	while (at < clause.size()) {
		const auto operation = operation_of(clause[at++]);
		if (!operation) {
			return false;
		}
		Action action{*operation, who, 0, false};
		for (; at < clause.size() && !operation_of(clause[at]); ++at) {
			const auto bits = bits_of(clause[at]);
			if (bits == 0 && clause[at] != 'X') {
				return false;
			}
			action.bits |= bits;
			action.has_x_if_executable = action.has_x_if_executable || bits == 0;
		}
		actions.push_back(action);
	}
	return true;
}

} // namespace chmod::mode::detail

namespace chmod::mode {

std::optional<Mode> parse(const std::string_view text)
{
	if (const auto octal = detail::octal(text)) {
		constexpr std::size_t ALL_DIGITS = 4;
		return Mode{{}, octal, text.size() < ALL_DIGITS};
	}
	Mode mode{};
	for (std::size_t start = 0; start <= text.size();) {
		const auto comma = text.find(',', start);
		const auto end = comma == std::string_view::npos ? text.size() : comma;
		if (!detail::add_clause(text.substr(start, end - start), mode.actions)) {
			return std::nullopt;
		}
		start = end + 1;
	}
	return mode;
}

std::uint32_t applied(const Mode &mode, const std::uint32_t old, const bool is_directory, const bool keeps_one_flag)
{
	if (mode.octal) {
		return *mode.octal | (is_directory && mode.keeps_set_group ? old & detail::SET_GROUP : 0);
	}
	auto result = old;
	for (const Action &action : mode.actions) {
		const auto who = keeps_one_flag ? detail::ALL : action.who;
		const bool adds_x = action.has_x_if_executable && (is_directory || (result & detail::EXECUTE) != 0);
		const auto bits = (action.bits | (adds_x ? detail::EXECUTE : 0)) & who;
		switch (action.operation) {
		case Operation::ADD: result |= bits; break;
		case Operation::REMOVE: result &= ~bits; break;
		case Operation::SET: result = (result & ~(who & 0777)) | bits; break;
		}
	}
	return result;
}

} // namespace chmod::mode
