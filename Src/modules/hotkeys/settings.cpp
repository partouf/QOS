// etc/hotkeys.conf (see settings.h)
#include "settings.h"

#include "qos/modules/keyboard.h"

#include <charconv>
#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>

namespace hotkeys::settings::detail {

using namespace std::literals;

constexpr std::int32_t MOST_VOLUME = 100;
constexpr std::int32_t TERMINALS = 8;

struct Name {
	std::string_view name;
	std::uint32_t code;
};

constexpr Name SPECIAL_KEYS[] = {
	{"volume_up"sv, keyboard::special::VOLUME_UP},
	{"volume_down"sv, keyboard::special::VOLUME_DOWN},
	{"mute"sv, keyboard::special::MUTE},
	{"play_pause"sv, keyboard::special::PLAY_PAUSE},
	{"stop"sv, keyboard::special::STOP},
	{"next"sv, keyboard::special::NEXT},
	{"previous"sv, keyboard::special::PREVIOUS},
};

constexpr Name KEYS[] = {
	{"space"sv, keyboard::key::SPACE},
	{"enter"sv, keyboard::key::ENTER},
	{"escape"sv, keyboard::key::ESCAPE},
	{"tab"sv, keyboard::key::TAB},
	{"left"sv, keyboard::key::LEFT},
	{"right"sv, keyboard::key::RIGHT},
	{"up"sv, keyboard::key::UP},
	{"down"sv, keyboard::key::DOWN},
	{"page_up"sv, keyboard::key::PAGE_UP},
	{"page_down"sv, keyboard::key::PAGE_DOWN},
};

// The next word of line, taken off it; empty if there is none
std::string_view take_word(std::string_view &line)
{
	constexpr auto BLANKS = " \t\r"sv;
	const auto start = line.find_first_not_of(BLANKS);
	if (start == line.npos) {
		line = {};
		return {};
	}
	line.remove_prefix(start);
	const auto word = line.substr(0, line.find_first_of(BLANKS));
	line.remove_prefix(word.size());
	return word;
}

template <typename Number>
std::optional<Number> number_in(std::string_view word, const int base = 10)
{
	if (word.starts_with('+')) {
		word.remove_prefix(1);
		if (word.starts_with('-')) {
			return std::nullopt;
		}
	}
	Number number{};
	const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), number, base);
	if (word.empty() || error != std::errc{} || end != word.data() + word.size()) {
		return std::nullopt;
	}
	return number;
}

std::optional<std::uint32_t> special_key(const std::string_view word)
{
	for (const auto &[name, code] : SPECIAL_KEYS) {
		if (name == word) {
			return code;
		}
	}
	if (word.starts_with("0x"sv)) {
		if (const auto code = number_in<std::uint32_t>(word.substr(2), 16); code && *code != 0 && *code <= keyboard::KEY) {
			return code;
		}
	}
	return std::nullopt;
}

std::optional<std::int32_t> typed_key(const std::string_view word)
{
	if (word.size() == 1) {
		const auto letter = word.front();
		if (letter >= 'a' && letter <= 'z') {
			return static_cast<std::int32_t>(keyboard::key::letter(letter));
		}
		if (letter == '0') {
			return static_cast<std::int32_t>(keyboard::key::DIGIT_0);
		}
		if (letter >= '1' && letter <= '9') {
			return static_cast<std::int32_t>(keyboard::key::DIGIT_1) + (letter - '1');
		}
	}
	for (const auto &[name, code] : KEYS) {
		if (name == word) {
			return static_cast<std::int32_t>(code);
		}
	}
	return std::nullopt;
}

// A number from lowest to highest
std::optional<std::int32_t> number_within(const std::string_view word, const std::int32_t lowest, const std::int32_t highest)
{
	const auto number = number_in<std::int32_t>(word);
	return number && *number >= lowest && *number <= highest ? number : std::nullopt;
}

} // namespace hotkeys::settings::detail

namespace hotkeys::settings {

std::expected<std::optional<Hotkey>, Error> read_line(std::string_view line)
{
	using namespace std::literals;
	line = line.substr(0, line.find('#'));
	const auto name = detail::take_word(line);
	if (name.empty()) {
		return std::nullopt;
	}
	const auto key = detail::special_key(name);
	if (!key) {
		return std::unexpected(Error::UNKNOWN_KEY);
	}
	const auto action = detail::take_word(line);
	Hotkey hotkey{*key, Action::MUTE, 0};
	std::optional<std::int32_t> amount = 0;
	if (action == "volume"sv) {
		hotkey.action = Action::VOLUME;
		amount = detail::number_within(detail::take_word(line), -detail::MOST_VOLUME, detail::MOST_VOLUME);
	} else if (action == "key"sv) {
		hotkey.action = Action::KEY;
		amount = detail::typed_key(detail::take_word(line));
	} else if (action == "terminal"sv) {
		hotkey.action = Action::TERMINAL;
		amount = detail::number_within(detail::take_word(line), 0, detail::TERMINALS - 1);
	} else if (action != "mute"sv) {
		return std::unexpected(Error::UNKNOWN_ACTION);
	}
	if (!amount) {
		return std::unexpected(Error::BAD_AMOUNT);
	}
	if (!detail::take_word(line).empty()) {
		return std::unexpected(Error::UNEXPECTED_WORD);
	}
	hotkey.amount = *amount;
	return hotkey;
}

} // namespace hotkeys::settings
