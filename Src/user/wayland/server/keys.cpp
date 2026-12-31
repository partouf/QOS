// QOS's keys as Wayland's (keys.h)

#include "keys.h"

#include "qos/modules/keyboard.h"

#include <iterator>

namespace wayland::server::keys::detail {

// Linux's code for each of QOS's (USB's), as bin/linux's raw keys have them
// (Src/user/linux/raw_keys.cpp; drivers/hid/usbhid/usbkbd.c)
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

// XKB's modifier bits in the usual keymaps
constexpr std::uint32_t XKB_SHIFT = 1u << 0;
constexpr std::uint32_t XKB_CONTROL = 1u << 2;
constexpr std::uint32_t XKB_MOD1 = 1u << 3;	// Alt
constexpr std::uint32_t XKB_MOD2 = 1u << 4;

} // namespace wayland::server::keys::detail

namespace wayland::server::keys {

std::optional<std::uint32_t> linux_code(const std::uint32_t key)
{
	if (key < std::size(detail::CODES)) {
		return detail::CODES[key] != 0 ? std::optional<std::uint32_t>{detail::CODES[key]} : std::nullopt;
	}
	const auto modifier = key - keyboard::key::LEFT_CTRL;
	return key >= keyboard::key::LEFT_CTRL && modifier < std::size(detail::MODIFIER_CODES)
		? std::optional<std::uint32_t>{detail::MODIFIER_CODES[modifier]}
		: std::nullopt;
}

std::uint32_t xkb_modifiers(const std::uint32_t modifiers)
{
	std::uint32_t mask = 0;
	if ((modifiers & keyboard::SHIFT) != 0) {
		mask |= detail::XKB_SHIFT;
	}
	if ((modifiers & keyboard::CTRL) != 0) {
		mask |= detail::XKB_CONTROL;
	}
	if ((modifiers & keyboard::ALT) != 0) {
		mask |= detail::XKB_MOD1;
	}
	return mask;
}

std::uint32_t xkb_locks(const bool is_num_lock_on)
{
	return is_num_lock_on ? detail::XKB_MOD2 : 0;
}

} // namespace wayland::server::keys
