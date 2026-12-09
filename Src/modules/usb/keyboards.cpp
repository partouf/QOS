// USB boot keyboards (see keyboards.h)
#include "keyboards.h"
#include "standard.h"
#include "xhci_registers.h"

#include "qos/modules/debug.h"
#include "qos/modules/keyboard.h"
#include "qos/modules/uptime.h"
#include "qos/text_line.h"

#include <cstdint>
#include <cstring>

namespace usb::keyboards::detail {

constexpr std::uint32_t MAX_KEYBOARDS = 8;
constexpr std::uint32_t REPEAT_DELAY_MILLISECONDS = 500;
constexpr std::uint32_t REPEAT_INTERVAL_MILLISECONDS = 33;
constexpr std::uint32_t KEY_PLACES = 6;
constexpr std::uint32_t FIRST_KEY_PLACE = 2;

struct Keyboard {
	xhci::Controller *controller;
	std::uint32_t slot;
	std::uint32_t dci;
	xhci::ProducerRing *ring;
	const volatile std::uint8_t *buffer;
	std::uint32_t buffer_physical;
	std::uint32_t length;
	std::uint8_t previous[standard::BOOT_REPORT_BYTES];
	std::uint32_t repeating;	// the key that repeats, 0 none
	std::uint32_t repeat_at;	// uptime::milliseconds() of its next repeat
	std::uint32_t errors;
};

Keyboard keyboards[MAX_KEYBOARDS];
std::uint32_t keyboard_count;

void ask_for_report(Keyboard &keyboard)
{
	keyboard.ring->push(xhci::Trb{keyboard.buffer_physical, 0, keyboard.length,
		xhci::trb_type(xhci::TRB_NORMAL) | xhci::TRB_COMPLETION | xhci::TRB_SHORT_PACKET});
	keyboard.controller->ring_doorbell(keyboard.slot, keyboard.dci);
}

bool holds(const std::uint8_t *report, const std::uint8_t key)
{
	for (std::uint32_t i = FIRST_KEY_PLACE; i < FIRST_KEY_PLACE + KEY_PLACES; ++i) {
		if (report[i] == key) {
			return true;
		}
	}
	return false;
}

void changed(Keyboard &keyboard, const std::uint32_t key, const bool released)
{
	keyboard::key_changed(key, released);
	if (!released && key < standard::FIRST_MODIFIER_KEY) {
		keyboard.repeating = key;
		keyboard.repeat_at = uptime::milliseconds() + REPEAT_DELAY_MILLISECONDS;
	} else if (released && key == keyboard.repeating) {
		keyboard.repeating = 0;
	}
}

void modifiers_changed(Keyboard &keyboard, const std::uint8_t before, const std::uint8_t after, const bool released)
{
	for (std::uint32_t bit = 0; bit < 8; ++bit) {
		const bool was = (before & 1u << bit) != 0;
		const bool is = (after & 1u << bit) != 0;
		if (was != is && is != released) {
			changed(keyboard, standard::FIRST_MODIFIER_KEY + bit, released);
		}
	}
}

// A new report: modifiers pressed, keys released, keys pressed, modifiers released
void take_report(Keyboard &keyboard, const std::uint8_t *report)
{
	if (report[FIRST_KEY_PLACE] == standard::ROLLOVER) {
		return;	// too many keys: it says nothing about which
	}
	const auto *previous = keyboard.previous;
	modifiers_changed(keyboard, previous[0], report[0], false);
	for (std::uint32_t i = FIRST_KEY_PLACE; i < FIRST_KEY_PLACE + KEY_PLACES; ++i) {
		if (previous[i] != 0 && !holds(report, previous[i])) {
			changed(keyboard, previous[i], true);
		}
	}
	for (std::uint32_t i = FIRST_KEY_PLACE; i < FIRST_KEY_PLACE + KEY_PLACES; ++i) {
		if (report[i] != 0 && !holds(previous, report[i])) {
			changed(keyboard, report[i], false);
		}
	}
	modifiers_changed(keyboard, previous[0], report[0], true);
	memcpy(keyboard.previous, report, standard::BOOT_REPORT_BYTES);
}

Keyboard *find(const xhci::Controller &controller, const std::uint32_t slot, const std::uint32_t dci)
{
	for (std::uint32_t i = 0; i < keyboard_count; ++i) {
		auto &keyboard = keyboards[i];
		if (keyboard.controller == &controller && keyboard.slot == slot && keyboard.dci == dci) {
			return &keyboard;
		}
	}
	return nullptr;
}

void log_error(const Keyboard &keyboard, const std::uint32_t code)
{
	qos::TextLine line;
	line.add("usb: keyboard in slot ").add_number(keyboard.slot).add(": transfer failed, completion code ")
		.add_number(code).add("\n");
	debug::log(line.view());
}

} // namespace usb::keyboards::detail

namespace usb::keyboards {

bool add(xhci::Controller &controller, const std::uint32_t slot, const std::uint32_t dci, xhci::ProducerRing &ring,
	const std::uintptr_t buffer, const std::uint32_t buffer_physical, const std::uint32_t length)
{
	if (detail::keyboard_count == detail::MAX_KEYBOARDS) {
		return false;
	}
	auto &keyboard = detail::keyboards[detail::keyboard_count];
	keyboard = detail::Keyboard{&controller, slot, dci, &ring, reinterpret_cast<const volatile std::uint8_t *>(buffer),
		buffer_physical, length, {}, 0, 0, 0};
	++detail::keyboard_count;
	detail::ask_for_report(keyboard);
	return true;
}

void transfer_done(xhci::Controller &controller, const xhci::Trb &event)
{
	auto *keyboard = detail::find(controller, xhci::slot_of(event.control), xhci::endpoint_of(event.control));
	if (keyboard == nullptr) {
		return;
	}
	const auto code = xhci::completion_of(event.status);
	if (code != xhci::COMPLETION_SUCCESS && code != xhci::COMPLETION_SHORT_PACKET) {
		// a halted endpoint (unplugged, or an error): no more reports asked for
		if (keyboard->errors++ == 0) {
			detail::log_error(*keyboard, code);
		}
		return;
	}
	const auto received = keyboard->length - xhci::residual_of(event.status);
	if (received >= standard::BOOT_REPORT_BYTES) {
		std::uint8_t report[standard::BOOT_REPORT_BYTES];
		for (std::uint32_t i = 0; i < standard::BOOT_REPORT_BYTES; ++i) {
			report[i] = keyboard->buffer[i];
		}
		detail::take_report(*keyboard, report);
	}
	detail::ask_for_report(*keyboard);
}

void repeat_keys()
{
	const auto now = uptime::milliseconds();
	for (std::uint32_t i = 0; i < detail::keyboard_count; ++i) {
		auto &keyboard = detail::keyboards[i];
		if (keyboard.repeating != 0 && static_cast<std::int32_t>(now - keyboard.repeat_at) >= 0) {
			keyboard::key_changed(keyboard.repeating, false);	// held already: published as a REPEAT
			keyboard.repeat_at = now + detail::REPEAT_INTERVAL_MILLISECONDS;
		}
	}
}

std::uint32_t count()
{
	return detail::keyboard_count;
}

} // namespace usb::keyboards
