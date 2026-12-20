// The G19's keys (see keys.h). Each report says which keys of its endpoint
// are held, a bit each; compared with the one before, the differences are
// published. Called from usb's event handling: short, interrupts off.
#include "keys.h"

#include "qos/modules/events.h"
#include "qos/modules/g19.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

namespace g19::keys::detail {

constexpr std::uint8_t LCD_KEYS = 0x81;
constexpr std::uint8_t G_KEYS = 0x83;
constexpr std::uint8_t KEYS_REPORT = 2;	// on G_KEYS
constexpr std::uint32_t FIRST_G_KEY_BIT = 8;	// bit n held: Key n + 1
constexpr std::uint32_t KEY_BITS = 24;

std::uint32_t topic = events::NONE;
std::atomic<std::uint32_t> held;	// both endpoints' bits (each changes only its own)

void publish_changes(const std::uint32_t mine, const std::uint32_t now)
{
	const auto before = held.load(std::memory_order_relaxed);
	const auto changed = (before ^ now) & mine;
	held.store((before & ~mine) | (now & mine), std::memory_order_relaxed);
	for (std::uint32_t bit = 0; bit < KEY_BITS; ++bit) {
		if ((changed & 1u << bit) != 0) {
			static_cast<void>(events::publish(events::Event{topic, (now & 1u << bit) != 0 ? KEY_DOWN : KEY_UP, bit + 1, 0, {}}));
		}
	}
}

// byte 0: a bit per key, SETTINGS in bit 0 to UP in bit 7 (byte 1: always 0x80)
void lcd_report(std::uintptr_t, const std::span<const std::byte> report)
{
	if (report.empty()) {
		return;
	}
	publish_changes(0xFFu, std::to_integer<std::uint32_t>(report[0]));
}

// report 2: byte 1 G1-G8, byte 2 G9-G12 in bits 0-3 and M1, M2, M3, MR in 4-7
// (byte 3: always 0x40)
void g_report(std::uintptr_t, const std::span<const std::byte> report)
{
	if (report.size() < 3 || std::to_integer<std::uint8_t>(report[0]) != KEYS_REPORT) {
		return;	// report 3 has G1-G12 as the keys F1-F12 (HID usages): not ours
	}
	const auto bits = std::to_integer<std::uint32_t>(report[1]) | std::to_integer<std::uint32_t>(report[2]) << 8;
	publish_changes(0xFFFFu << FIRST_G_KEY_BIT, bits << FIRST_G_KEY_BIT);
}

} // namespace g19::keys::detail

namespace g19::keys {

bool start(const usb::Claimed device)
{
	detail::topic = events::create_topic(KEYS_TOPIC, 0);
	if (detail::topic == events::NONE) {
		return false;
	}
	const bool is_lcd = usb::listen(device, detail::LCD_KEYS, &detail::lcd_report, 0);
	const bool is_g = usb::listen(device, detail::G_KEYS, &detail::g_report, 0);
	return is_lcd && is_g;
}

} // namespace g19::keys
