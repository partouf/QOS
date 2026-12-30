// The ring 0 module hotkeys (interface qos/modules/hotkeys.h): has the keyboard's special keys
// (keyboard::SPECIAL_TOPIC) do something, as etc/hotkeys.conf says. Its file
// is settings.cpp's, what a key does actions.cpp's. This file holds the
// export, init and the loop that takes the keys.
#include "actions.h"
#include "settings.h"

#include "qos/config_file.h"
#include "qos/memory.h"
#include "qos/spinlock.h"
#include "qos/abi/module_api.h"
#include "qos/modules/debug.h"
#include "qos/modules/events.h"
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

constexpr std::string_view PATH = "etc/hotkeys.conf";

std::vector<settings::Hotkey> *known;	// made by init
constinit qos::SpinLock lock;		// known
std::uint32_t mailbox;

// Nothing if it isn't there
std::optional<std::vector<settings::Hotkey>> read_file()
{
	const auto text = qos::config::load(PATH);
	if (!text) {
		return std::nullopt;
	}
	qos::config::Reader file{*text};
	auto hotkeys = settings::read_hotkeys(file);
	qos::config::print_problems(PATH, file.problems());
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
		&& uptime::in_background(&take_keys, 0) ? 0 : 1;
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

void hotkeys::add_sound(const std::span<const char> sound)
{
	Sound added;
	if (sound.size() == sizeof(added)) {
		memcpy(&added, sound.data(), sizeof(added));
		actions::set_sound(added);
	}
}

namespace hotkeys::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<hotkeys::reload>("reload", qos::module_api::up_to_clearance(programs::CLEARANCE_DAEMONS)),
	qos::module_api::export_function<static_cast<void (*)(std::span<const char>)>(hotkeys::add_sound)>("add_sound",
		qos::module_api::MODULES_ONLY),
};

} // namespace hotkeys::detail

QOS_MODULE("hotkeys", hotkeys::detail::EXPORTS, hotkeys::detail::init);
