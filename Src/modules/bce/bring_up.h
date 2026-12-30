#pragma once
// Bringing a BCM5709/5716 up, step by step (bring_up.cpp; the steps:
// Docs/Bce.md): which chip it is, the reset in agreement with the
// bootcode, the chip's own setup with the firmware loaded into its
// processors, and the blocks started. Each step prints what it found and,
// when it fails, why ("bce N: ..."); false stops the card there.

#include "chip.h"
#include "firmware_file.h"

#include "qos/net/network_device.h"

#include <cstdint>
#include <span>

namespace bce::bring_up {

// What the chip says about itself before the reset
struct Identity {
	std::uint32_t chip_id;
	std::uint32_t bootcode_version;	// its three bytes from the top: major, minor, fix
	bool has_management;	// management firmware (ASF/IPMI/NC-SI) running on the chip
};

// The chip is a 5709/5716 of a production step this driver knows, with a
// copper port, its shared memory found
bool identify(chip::Chip &chip, std::uint32_t card, Identity &identity);

// The chip reset, the bootcode told before and after
bool reset(chip::Chip &chip, std::uint32_t card);

// DMA, the context pages (physical addresses, one per 4KB page), the
// firmware into the processors (RXP left halted: start_blocks starts
// it), the mailbox queue and page sizes
bool set_up(chip::Chip &chip, std::uint32_t card, const firmware::Firmware &firmware,
	std::span<const std::uint32_t> context_pages, bool has_management);

// The MAC address, the status and statistics blocks (physical), the
// coalescing timers, DMA on, the bootcode's last word, the receive
// processor and the rest of the blocks started; with has_interrupts the
// chip masks itself after each interrupt it sends (still masked here)
bool start_blocks(chip::Chip &chip, std::uint32_t card, const qos::net::MacAddress &mac, std::uint32_t status_block,
	std::uint32_t statistics_block, bool has_management, bool has_interrupts);

// The MAC address as the bootcode keeps it in shared memory
qos::net::MacAddress mac_address(chip::Chip &chip);

} // namespace bce::bring_up
