#pragma once

// Calling BIOS interrupts from protected mode (Src/include/bios.inc).
//
//   qos::bios::Regs regs{};
//   regs.eax = 0x0800;		// AH = 08h: get drive parameters
//   regs.edx = drive;
//   bios_interrupt(0x13, &regs);
//   if (regs.carry()) ...
//
// Each call switches to real mode and back, with interrupts enabled
// during the BIOS call. Buffers passed to the BIOS (ES:BX etc.) must be
// below 1MB, addressed as segment:offset; everything in stage 2 is below
// 64KB, so segment 0 and the plain address work.

#include "qos/qos.h"

#include <cstdint>

namespace qos::bios {

// Layout shared with bios.inc (BIOS_REGS_*)
struct [[gnu::packed]] Regs {
	std::uint32_t eax;
	std::uint32_t ebx;
	std::uint32_t ecx;
	std::uint32_t edx;
	std::uint32_t esi;
	std::uint32_t edi;
	std::uint32_t ebp;
	std::uint16_t ds;
	std::uint16_t es;
	std::uint32_t eflags;	// after the call

	constexpr bool carry() const { return (eflags & 1u) != 0; }
	constexpr std::uint8_t ah() const { return static_cast<std::uint8_t>(eax >> 8); }
};
static_assert(sizeof(Regs) == 36);

} // namespace qos::bios

QOS_C_CALL void bios_interrupt(std::uint8_t number, qos::bios::Regs *regs);
