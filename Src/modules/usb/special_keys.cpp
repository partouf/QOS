// USB keyboards' special keys (see special_keys.h)
#include "special_keys.h"
#include "xhci_registers.h"

#include "qos/modules/debug.h"
#include "qos/modules/keyboard.h"
#include "qos/modules/uptime.h"
#include "qos/text_line.h"

#include <algorithm>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace usb::special_keys::detail {

constexpr std::uint32_t REPEAT_DELAY = 500;	// milliseconds
constexpr std::uint32_t REPEAT_INTERVAL = 100;	// slower than letters: these are steps

struct Source {
	xhci::Controller *controller;
	std::uint32_t slot;
	std::uint32_t dci;
	xhci::ProducerRing *ring;
	const volatile std::uint8_t *buffer;
	std::uint32_t buffer_physical;
	std::uint32_t length;
	hid::ConsumerKeys keys;
	std::vector<std::uint16_t> held;
	std::uint32_t repeating = 0;	// the key that repeats, 0: none
	std::uint32_t repeat_at = 0;	// uptime::milliseconds
};

std::vector<Source> *sources;	// made by the first add: no global constructors

void ask_for_report(const Source &source)
{
	source.ring->push(xhci::Trb{source.buffer_physical, 0, source.length,
		xhci::trb_type(xhci::TRB_NORMAL) | xhci::TRB_COMPLETION | xhci::TRB_SHORT_PACKET});
	source.controller->ring_doorbell(source.slot, source.dci);
}

void take_report(Source &source, const std::span<const std::uint8_t> report)
{
	std::vector<std::uint16_t> held;
	if (!source.keys.held_in(report, held)) {
		return;	// about something else
	}
	for (const auto key : source.held) {
		if (!std::ranges::contains(held, key)) {
			keyboard::special_changed(key, true);
			if (source.repeating == key) {
				source.repeating = 0;
			}
		}
	}
	for (const auto key : held) {
		if (!std::ranges::contains(source.held, key)) {
			keyboard::special_changed(key, false);
			source.repeating = key;
			source.repeat_at = uptime::milliseconds() + REPEAT_DELAY;
		}
	}
	source.held = std::move(held);
}

} // namespace usb::special_keys::detail

namespace usb::special_keys {

void add(xhci::Controller &controller, const std::uint32_t slot, const std::uint32_t dci, xhci::ProducerRing &ring,
	const std::uintptr_t buffer, const std::uint32_t buffer_physical, const std::uint32_t length, hid::ConsumerKeys keys)
{
	if (detail::sources == nullptr) {
		detail::sources = new std::vector<detail::Source>{};
	}
	detail::sources->push_back(detail::Source{&controller, slot, dci, &ring, reinterpret_cast<const volatile std::uint8_t *>(buffer),
		buffer_physical, length, std::move(keys), {}});
	detail::ask_for_report(detail::sources->back());
}

void transfer_done(xhci::Controller &controller, const xhci::Trb &event)
{
	if (detail::sources == nullptr) {
		return;
	}
	const auto source = std::ranges::find_if(*detail::sources, [&](const detail::Source &one) {
		return one.controller == &controller && one.slot == xhci::slot_of(event.control)
			&& one.dci == xhci::endpoint_of(event.control);
	});
	if (source == detail::sources->end()) {
		return;
	}
	const auto code = xhci::completion_of(event.status);
	if (code != xhci::COMPLETION_SUCCESS && code != xhci::COMPLETION_SHORT_PACKET) {
		// a halted endpoint (unplugged, or an error): no more reports asked for
		qos::TextLine line;
		debug::log(line.add("usb: special keys in slot ").add_number(source->slot).add(": transfer failed, completion code ")
			.add_number(code).add("\n").view());
		return;
	}
	const auto received = source->length - std::min(source->length, xhci::residual_of(event.status));
	const std::vector<std::uint8_t> report(source->buffer, source->buffer + received);
	detail::take_report(*source, report);
	detail::ask_for_report(*source);
}

void repeat_keys()
{
	if (detail::sources == nullptr) {
		return;
	}
	const auto now = uptime::milliseconds();
	for (auto &source : *detail::sources) {
		if (source.repeating != 0 && static_cast<std::int32_t>(now - source.repeat_at) >= 0) {
			keyboard::special_changed(source.repeating, false);	// held already: published as a REPEAT
			source.repeat_at = now + detail::REPEAT_INTERVAL;
		}
	}
}

} // namespace usb::special_keys
