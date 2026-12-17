// etc/hotkeys.conf (see settings.h)
#include "settings.h"

#include "qos/modules/keyboard.h"

#include <charconv>
#include <cstdint>
#include <string_view>
#include <vector>

namespace hotkeys::settings::detail {

using namespace std::literals;

constexpr std::int32_t MOST_VOLUME = 100;
constexpr std::int32_t TERMINALS = 8;

using Name = qos::config::Named<std::uint32_t>;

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

// The next word of file's line: a name above, or 0x and the key's number
std::uint32_t special_key(qos::config::Reader &file)
{
	const auto word = file.word();
	if (const auto code = qos::config::meaning_of<std::uint32_t>(word, SPECIAL_KEYS)) {
		return *code;
	}
	std::uint32_t code = 0;
	const auto *const last = word.data() + word.size();
	if (word.starts_with("0x"sv)) {
		const auto [end, error] = std::from_chars(word.data() + 2, last, code, 16);
		if (error == std::errc{} && end == last && code != 0 && code <= keyboard::KEY) {
			return code;
		}
	}
	file.refuse("no such key"sv);
	return 0;
}

// The next word: a letter, a digit, or a name above
std::uint32_t typed_key(qos::config::Reader &file)
{
	const auto word = file.word();
	if (word.size() == 1) {
		const auto letter = word.front();
		if (letter >= 'a' && letter <= 'z') {
			return keyboard::key::letter(letter);
		}
		if (letter == '0') {
			return keyboard::key::DIGIT_0;
		}
		if (letter >= '1' && letter <= '9') {
			return keyboard::key::DIGIT_1 + static_cast<std::uint32_t>(letter - '1');
		}
	}
	const auto code = qos::config::meaning_of<std::uint32_t>(word, KEYS);
	if (!code) {
		file.refuse("after key comes a letter, a digit or a key's name"sv);
	}
	return code.value_or(0);
}

} // namespace hotkeys::settings::detail

namespace hotkeys::settings {

std::vector<Hotkey> read_hotkeys(qos::config::Reader &file)
{
	using namespace std::literals;
	std::vector<Hotkey> hotkeys;
	while (file.next_line()) {
		Hotkey hotkey{detail::special_key(file), Action::MUTE, 0};
		hotkey.action = file.one_of<Action>(
			{{"volume"sv, Action::VOLUME}, {"mute"sv, Action::MUTE}, {"key"sv, Action::KEY}, {"terminal"sv, Action::TERMINAL}});
		switch (hotkey.action) {
		case Action::VOLUME:
			hotkey.amount = file.number(-detail::MOST_VOLUME, detail::MOST_VOLUME);
			break;
		case Action::KEY:
			hotkey.amount = static_cast<std::int32_t>(detail::typed_key(file));
			break;
		case Action::TERMINAL:
			hotkey.amount = file.number(0, detail::TERMINALS - 1);
			break;
		case Action::MUTE:
			break;
		}
		if (file.is_line_good()) {
			std::erase_if(hotkeys, [&hotkey](const Hotkey &other) { return other.key == hotkey.key; });
			hotkeys.push_back(hotkey);
		}
	}
	return hotkeys;
}

} // namespace hotkeys::settings
