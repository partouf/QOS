// The ring 0 module hotkeys (interface qos/modules/hotkeys.h): has the keyboard's special keys
// (keyboard::SPECIAL_TOPIC) do something, as etc/hotkeys.conf says. Its file
// is settings.cpp's, what a key does actions.cpp's. This file holds the
// export, init and the loop that takes the keys.
#include "actions.h"
#include "settings.h"

#include "qos/spinlock.h"
#include "qos/abi/module_api.h"
#include "qos/modules/debug.h"
#include "qos/modules/events.h"
#include "qos/modules/fs.h"
#include "qos/modules/hotkeys.h"
#include "qos/modules/keyboard.h"
#include "qos/modules/programs.h"
#include "qos/modules/uptime.h"
#include "qos/text_line.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace hotkeys::detail {

constexpr std::string_view FILE = "etc/hotkeys.conf";

std::vector<settings::Hotkey> *known;	// made by init: no global constructors
constinit qos::SpinLock lock;		// known
std::uint32_t mailbox;

std::string_view text_of(const settings::Error error)
{
	switch (error) {
	case settings::Error::UNKNOWN_KEY: return "no such key";
	case settings::Error::UNKNOWN_ACTION: return "no such action";
	case settings::Error::BAD_AMOUNT: return "the action needs something else after it";
	case settings::Error::UNEXPECTED_WORD: return "a word too many";
	}
	return "";
}

// Nothing if it isn't there
std::optional<std::vector<settings::Hotkey>> read_file()
{
	constexpr std::uint32_t MOST = 4096;
	std::vector<char> bytes(MOST);
	const auto count = fs::read(FILE, 0, std::span<char>{bytes});
	if (count == fs::NO_SIZE) {
		return std::nullopt;
	}
	std::vector<settings::Hotkey> hotkeys;
	std::string_view text{bytes.data(), count};
	for (std::uint32_t number = 1; !text.empty(); ++number) {
		const auto line = text.substr(0, text.find('\n'));
		text.remove_prefix(std::min(line.size() + 1, text.size()));
		const auto hotkey = settings::read_line(line);
		if (!hotkey) {
			qos::TextLine message;
			debug::print(message.add(FILE).add(" line ").add_number(number).add(": ").add(text_of(hotkey.error())).add("\n").view());
		} else if (*hotkey) {
			hotkeys.push_back(**hotkey);
		}
	}
	return hotkeys;
}

std::optional<settings::Hotkey> find(const std::uint32_t key)
{
	const qos::SpinLock::Hold hold{lock};
	const auto found = std::ranges::find(*known, key, &settings::Hotkey::key);
	return found != known->end() ? std::optional{*found} : std::nullopt;
}

// The boot processor's loop, at least every 10 ms
void take_keys(std::uintptr_t)
{
	events::Event event{};
	while (events::receive(mailbox, event)) {
		if (event.kind != keyboard::KEY_DOWN) {
			continue;
		}
		const auto key = keyboard::key_of(event.data[0]);
		if (const auto hotkey = find(key)) {
			actions::carry_out(*hotkey, (event.data[0] & keyboard::REPEAT) != 0);
			continue;
		}
		qos::TextLine line;
		debug::log(line.add("hotkeys: nothing for key ").add_hex(key).add("\n").view());
	}
}

std::uint32_t init(const qos::module_api::Environment &)
{
	known = new std::vector<settings::Hotkey>{read_file().value_or(std::vector<settings::Hotkey>{})};
	mailbox = events::new_mailbox();
	return mailbox != events::NONE
		&& events::subscribe(mailbox, events::find_topic(keyboard::SPECIAL_TOPIC), events::ANY) != events::NONE
		&& uptime::in_background(reinterpret_cast<std::uintptr_t>(&take_keys), 0) ? 0 : 1;
}

} // namespace hotkeys::detail

bool hotkeys::reload()
{
	auto hotkeys = detail::read_file();
	if (!hotkeys) {
		return false;
	}
	const qos::SpinLock::Hold hold{detail::lock};
	std::swap(*detail::known, *hotkeys);	// the old ones go without the lock
	return true;
}

namespace hotkeys::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<hotkeys::reload>("reload", qos::module_api::up_to_group(programs::GROUP_DAEMONS)),
};

} // namespace hotkeys::detail

QOS_MODULE("hotkeys", hotkeys::detail::EXPORTS, hotkeys::detail::init);
