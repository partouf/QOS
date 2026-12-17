// Host test of the HID report descriptors (Src/modules/usb): built with the
// host compiler, the module's file unchanged (tools/tests/run.sh).
#include "report_descriptor.h"

#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

int checks = 0;
int failed = 0;

void check(const bool ok, const char *what)
{
	++checks;
	if (!ok) {
		++failed;
		std::printf("FAILED: %s\n", what);
	}
}

using Bytes = std::vector<std::uint8_t>;
using Keys = std::vector<std::uint16_t>;

// Volume up, down and mute as a bit each, then 5 to fill up; no numbers
const Bytes BITS{0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x15, 0x00, 0x25, 0x01, 0x09, 0xE9, 0x09, 0xEA, 0x09, 0xE2, 0x75, 0x01,
	0x95, 0x03, 0x81, 0x02, 0x95, 0x05, 0x81, 0x01, 0xC0};

// Report 1 a mouse's (8 buttons, two bytes), report 2 one 16-bit key of
// usages 1 to 0x23C, as many keyboards have it
const Bytes LIST{0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, 0x01, 0x05, 0x09, 0x19, 0x01, 0x29, 0x08, 0x15, 0x00, 0x25, 0x01,
	0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x75, 0x08, 0x95, 0x02, 0x81, 0x06, 0xC0,
	0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x02, 0x19, 0x01, 0x2A, 0x3C, 0x02, 0x15, 0x01, 0x26, 0x3C, 0x02, 0x95, 0x01,
	0x75, 0x10, 0x81, 0x00, 0xC0};

void test_bits()
{
	const auto keys = usb::hid::ConsumerKeys::read(BITS);
	Keys held;
	check(!keys.is_empty(), "bits: has keys");
	check(keys.held_in(Bytes{0x01}, held) && held == Keys{0xE9}, "bits: volume up");
	check(keys.held_in(Bytes{0x06}, held) && held == Keys{0xEA, 0xE2}, "bits: volume down and mute");
	check(keys.held_in(Bytes{0xF8}, held) && held.empty(), "bits: what fills up is no key");
	check(!keys.held_in(Bytes{}, held), "bits: an empty report");
}

void test_list()
{
	const auto keys = usb::hid::ConsumerKeys::read(LIST);
	Keys held;
	check(keys.held_in(Bytes{0x02, 0xE9, 0x00}, held) && held == Keys{0xE9}, "list: volume up");
	check(keys.held_in(Bytes{0x02, 0x23, 0x02}, held) && held == Keys{0x223}, "list: a usage above 255");
	check(keys.held_in(Bytes{0x02, 0x00, 0x00}, held) && held.empty(), "list: none held");
	check(keys.held_in(Bytes{0x02, 0x3D, 0x02}, held) && held.empty(), "list: past the last");
	check(!keys.held_in(Bytes{0x01, 0xE9, 0x00, 0x00}, held), "list: the mouse's report");
	check(!keys.held_in(Bytes{0x02, 0xE9}, held), "list: too short");
}

void test_broken()
{
	using usb::hid::ConsumerKeys;
	check(ConsumerKeys::read({}).is_empty(), "broken: nothing");
	check(ConsumerKeys::read(Bytes{0x05}).is_empty(), "broken: an item without its value");
	check(ConsumerKeys::read(Bytes{0xB4}).is_empty(), "broken: pop without push");
	check(ConsumerKeys::read(Bytes{0xFE}).is_empty(), "broken: a long item cut off");
	// 0xFFFFFFFF values of 0xFFFFFFFF bits
	check(ConsumerKeys::read(Bytes{0x05, 0x0C, 0x09, 0xE9, 0x77, 0xFF, 0xFF, 0xFF, 0xFF, 0x97, 0xFF, 0xFF, 0xFF, 0xFF, 0x81, 0x02})
		.is_empty(), "broken: a report too big");
	// Every descriptor cut off anywhere, and every byte of it changed: no crash
	Keys held;
	const Bytes report{0x02, 0xFF, 0xFF, 0xFF, 0xFF};
	for (const auto &whole : {BITS, LIST}) {
		for (std::size_t size = 0; size < whole.size(); ++size) {
			ConsumerKeys::read(Bytes(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(size))).held_in(report, held);
			for (std::uint32_t value = 0; value < 256; ++value) {
				auto changed = whole;
				changed[size] = static_cast<std::uint8_t>(value);
				ConsumerKeys::read(changed).held_in(report, held);
			}
		}
	}
	check(true, "broken: all survived");
}

} // namespace

int main()
{
	test_bits();
	test_list();
	test_broken();
	std::printf("report_descriptor: %d checks, %d failed\n", checks, failed);
	return failed;
}
