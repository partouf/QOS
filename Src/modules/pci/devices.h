#pragma once
// The machine's PCI devices (devices.cpp): every bus, slot and function
// looked at once by scan(), and what was found kept; the list doesn't
// change after that, so reading it needs no lock.
#include "qos/modules/pci.h"

#include <cstdint>

namespace pci::devices {

// What scan() found about one function
struct Found {
	Device device;
	Bar bars[BARS];	// size 0: none
};

void scan();
std::uint32_t count();
const Found *find(std::uint32_t index);	// nullptr past the last

} // namespace pci::devices
