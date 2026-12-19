// Key codes (raw_keys.h)
#include "raw_keys.h"
#include "translation.h"

#include "qos/modules/channels.h"
#include "qos/modules/keyboard.h"
#include "qos/runtime/events.h"

#include <cerrno>
#include <iterator>
#include <span>
#include <utility>

namespace linux_layer::raw_keys::detail {

constexpr std::uint32_t GET_TYPE = 0x4B33;	// KDGKBTYPE
constexpr std::uint32_t GET_MODE = 0x4B44;	// KDGKBMODE
constexpr std::uint32_t SET_MODE = 0x4B45;	// KDSKBMODE, the mode itself as argument
constexpr char PC_KEYBOARD = 2;			// KB_101
constexpr std::int32_t MODE_TEXT = 1;		// K_XLATE
constexpr std::int32_t MODE_CODES = 2;		// K_MEDIUMRAW

constexpr std::uint8_t CAME_UP = 0x80;

// Linux's code for each of QOS's (USB's): drivers/hid/usbhid/usbkbd.c
constexpr std::uint8_t CODES[] = {
	0, 0, 0, 0, 30, 48, 46, 32, 18, 33, 34, 35, 23, 36, 37, 38,
	50, 49, 24, 25, 16, 19, 31, 20, 22, 47, 17, 45, 21, 44, 2, 3,
	4, 5, 6, 7, 8, 9, 10, 11, 28, 1, 14, 15, 57, 12, 13, 26,
	27, 43, 43, 39, 40, 41, 51, 52, 53, 58, 59, 60, 61, 62, 63, 64,
	65, 66, 67, 68, 87, 88, 99, 70, 119, 110, 102, 104, 111, 107, 109, 106,
	105, 108, 103, 69, 98, 55, 74, 78, 96, 79, 80, 81, 75, 76, 77, 71,
	72, 73, 82, 83, 86, 127,
};
constexpr std::uint8_t MODIFIER_CODES[] = {29, 42, 56, 125, 97, 54, 100, 126};	// from LEFT_CTRL on
static_assert(CODES[keyboard::key::UP] == 103 && CODES[keyboard::key::ENTER] == 28 && CODES[keyboard::key::MENU] == 127);

// 0: none
std::uint8_t code_of(const std::uint32_t key)
{
	if (key < std::size(CODES)) {
		return CODES[key];
	}
	const auto modifier = key - keyboard::key::LEFT_CTRL;
	return modifier < std::size(MODIFIER_CODES) ? MODIFIER_CODES[modifier] : 0;
}

qos::runtime::Topic topic;
bool is_on = false;
bool waits = true;

std::int32_t start()
{
	const auto terminal = channels::terminal_of(channels::IN);
	auto keys = qos::runtime::Topic::find(keyboard::TOPIC);
	if (terminal == channels::NOT_A_TERMINAL || !keys || !keys.subscribe(static_cast<std::uint32_t>(terminal))) {
		return -translation::linux_error(ENOTTY);
	}
	topic = std::move(keys);
	is_on = true;
	return 0;
}

} // namespace linux_layer::raw_keys::detail

namespace linux_layer::raw_keys {

bool is_on()
{
	return detail::is_on;
}

void set_waiting(const bool waits)
{
	detail::waits = waits;
}

std::int32_t control(const std::uint32_t request, void *const argument)
{
	switch (request) {
	case detail::GET_TYPE:
		*static_cast<char *>(argument) = detail::PC_KEYBOARD;
		return 0;
	case detail::GET_MODE:
		*static_cast<std::int32_t *>(argument) = detail::is_on ? detail::MODE_CODES : detail::MODE_TEXT;
		return 0;
	case detail::SET_MODE:
		if (static_cast<std::int32_t>(reinterpret_cast<std::uintptr_t>(argument)) == detail::MODE_CODES) {
			return detail::is_on ? 0 : detail::start();
		}
		leave();
		return 0;
	default:
		return -translation::linux_error(ENOTTY);
	}
}

std::int32_t read(void *const into, const std::uint32_t size)
{
	auto *const codes = static_cast<std::uint8_t *>(into);
	std::uint32_t count = 0;
	while (count < size) {
		events::Event event{};
		if (!qos::runtime::Mailbox::receive(event)) {
			if (count != 0) {
				break;
			}
			if (!detail::waits) {
				return -translation::linux_error(EAGAIN);
			}
			qos::runtime::Mailbox::wait();
			continue;
		}
		if (event.kind != keyboard::KEY_DOWN && event.kind != keyboard::KEY_UP) {
			continue;
		}
		if (const auto code = detail::code_of(keyboard::key_of(event.data[0])); code != 0) {
			codes[count++] = event.kind == keyboard::KEY_UP ? code | detail::CAME_UP : code;
		}
	}
	return static_cast<std::int32_t>(count);
}

void leave()
{
	if (!detail::is_on) {
		return;
	}
	detail::is_on = false;
	detail::topic.unsubscribe();
	const auto modes = channels::mode(channels::IN);
	if (modes == channels::NO_MODES) {
		return;
	}
	static_cast<void>(channels::set_mode(channels::IN, modes & channels::MODE_NL_TO_CRNL));	// also an unfinished line can be read then
	char typed[64];
	while (channels::read_within(channels::IN, std::span<char>{typed}, 0) != 0) {
	}
	static_cast<void>(channels::set_mode(channels::IN, modes));
}

} // namespace linux_layer::raw_keys
