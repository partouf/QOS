#pragma once

// A HID device's description of its reports (HID 1.11, 6.2.2), as far as
// the special keys need it: where in an input report the keys of the
// consumer page (volume, play, ...) are. Pure: only standard headers
// (host-tested, tools/tests).
//
//   const auto keys = usb::hid::ConsumerKeys::read(descriptor);
//   keys.held_in(report, held);	// the usages of the keys held

#include <cstdint>
#include <span>
#include <vector>

namespace usb::hid {

class ConsumerKeys {
public:
	// An empty one if the descriptor has none, or is broken
	static ConsumerKeys read(std::span<const std::uint8_t> descriptor);

	bool is_empty() const { return fields_.empty(); }

	// Whether report says something about these keys (a device may have other
	// reports, told apart by the number in their first byte); then held is
	// the usages of those held
	bool held_in(std::span<const std::uint8_t> report, std::vector<std::uint16_t> &held) const;

private:
	// Usages [first, last], in the order the descriptor names them
	struct Usages {
		std::uint32_t first;	// the page in the high half
		std::uint32_t last;
	};
	// Values of the same size, one after the other, in a report
	struct Field {
		std::uint8_t report;		// its number, 0: the device has only one, without a number
		bool is_list;			// each value is which key is held, else: each a key, held if not 0
		std::uint32_t first_bit;	// after the report's number
		std::uint32_t bits;		// of a value
		std::uint32_t count;
		std::int32_t lowest;		// in a list: the value that means the first usage
		std::vector<Usages> usages;
	};
	class Reader;

	static std::uint16_t key_of(const Field &field, std::uint32_t index);

	std::vector<Field> fields_;
	bool has_numbers_ = false;
};

} // namespace usb::hid
