#pragma once

// Handed from stage 2 to QKernel: stage 2 jumps to QKernel's _start with
// EAX = const BootInfo *. The struct lives in stage 2's memory, which
// QKernel may reuse, so QKernel copies it first.

#include <cstdint>

namespace qos {

struct BootInfo {
	static constexpr std::uint32_t MAGIC = 0x424F4F51;	// "QBOO" in memory

	std::uint32_t magic = MAGIC;
	std::uint32_t size = sizeof(BootInfo);	// for later, larger versions
	std::uint8_t boot_drive = 0;
	std::uint8_t vga_attr = 0;
	std::uint32_t vga_cursor = 0;		// where stage 2 stopped printing
};

// QKernel's load and run address (Src/Root/qkernel.ld)
constexpr std::uintptr_t QKERNEL_ADDRESS = 0x100000;

} // namespace qos
