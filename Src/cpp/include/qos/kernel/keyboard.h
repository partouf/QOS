#pragma once

// The PS/2 keyboard (QKernel, Src/cpp/kernel/keyboard.cpp), through the
// 8042 controller as the BIOS left it (scan code set 1, translated): IRQ 1
// through the I/O APIC (Docs/APIC.md, milestone 5). For now every key
// press is printed as it arrives (US layout, letters, digits, punctuation,
// shift, Enter, Space); later it is to be published as an event.

#include "qos/qos.h"

#include <cstdint>

namespace qos::keyboard {

constexpr std::uint8_t IRQ = 1;		// ISA IRQ

// Empty the controller's output buffer and route IRQ 1 to this processor;
// the vector, 0 if it couldn't be routed (no I/O APIC)
QOS_CALL std::uint8_t init();

// The interrupt: read the scan code from port 0x60 and print the key.
// irq_handler (irq.cpp) calls it, then sends the EOI.
QOS_CALL void handle_interrupt();

// Scan codes read since init(), make and break codes
QOS_CALL std::uint32_t scan_code_count();

} // namespace qos::keyboard
