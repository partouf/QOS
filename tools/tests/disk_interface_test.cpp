// Host test of finding a disk in a USB device's configuration
// (Src/modules/usb): built with the host compiler, the module's file
// unchanged (tools/tests/run.sh).
#include "disk_interface.h"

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
using usb::DiskInterface;

// A card reader's: one interface, bulk in 0x81 and out 0x02, 512 bytes each
const Bytes READER{9, 2, 32, 0, 1, 1, 0, 0x80, 250, 9, 4, 0, 0, 2, 8, 6, 0x50, 0, 7, 5, 0x81, 2, 0, 2, 0, 7, 5, 0x02, 2, 0, 2, 0};

} // namespace

int main()
{
	const auto found = DiskInterface::find(READER);
	check(found && found->in.address == 0x81 && found->out.address == 0x02 && found->in.max_packet == 512
		&& found->number == 0 && found->configuration == 1, "a card reader");
	auto other = READER;
	other[14] = 3;	// a keyboard's class
	check(!DiskInterface::find(other), "not a disk");
	other = READER;
	other[16] = 0x62;	// UAS
	check(!DiskInterface::find(other), "another way of talking to it");
	other = READER;
	other[12] = 1;	// another setting of the interface
	check(!DiskInterface::find(other), "not the usual setting");
	other = READER;
	other[27] = 0x82;	// both in
	check(!DiskInterface::find(other), "no way out");
	other = READER;
	other[9] = 0;	// a descriptor of no length
	check(!DiskInterface::find(other), "a length of 0");
	for (std::size_t size = 0; size < READER.size(); ++size) {
		const Bytes part(READER.begin(), READER.begin() + static_cast<std::ptrdiff_t>(size));
		check(!DiskInterface::find(part), "cut off");
		for (std::uint32_t value = 0; value < 256; ++value) {
			other = READER;
			other[size] = static_cast<std::uint8_t>(value);
			static_cast<void>(DiskInterface::find(other));
		}
	}
	std::printf("disk_interface: %d checks, %d failed\n", checks, failed);
	return failed;
}
