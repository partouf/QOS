#pragma once

// The PS/2 keyboard (QKernel, Src/cpp/kernel/devices/keyboard.cpp), through the
// 8042 controller as the BIOS left it (scan code set 1, translated): IRQ 1
// through the I/O APIC (Docs/APIC.md, milestone 5). Every key is published
// on the event topic keyboard::TOPIC (qos/modules/keyboard.h): KEY_DOWN,
// KEY_UP and CHAR, straight from the interrupt handler.

#include "qos/qos.h"

#include <cstdint>

namespace qos::keyboard {

constexpr std::uint8_t IRQ = 1;		// ISA IRQ

// Empty the controller's output buffer, create the topic and route IRQ 1
// to this processor; the vector, 0 if it couldn't be routed (no I/O APIC)
// or the topic not made
QOS_CALL std::uint8_t init();

// The interrupt: read the scan code from port 0x60, if one waits, and
// publish what it means. irq_handler (irq.cpp) calls it, then sends the EOI.
QOS_CALL void handle_interrupt();

// Scan codes read since init(), make and break codes
QOS_CALL std::uint32_t scan_code_count();

// A key of another keyboard (the module usb's) went down or up: published
// as the PS/2 keys are, without a scan code. Any processor.
QOS_CALL void key_changed(std::uint32_t logical, bool released);
// The same for a special key (keyboard::special), on keyboard::SPECIAL_TOPIC
QOS_CALL void special_changed(std::uint32_t key, bool released);

// The lights that are on (keyboard::NUM_LOCK_LIGHT, ...): sent to the PS/2
// keyboard, whose answers the interrupt takes; never waits. Any processor.
QOS_CALL void set_lights(std::uint32_t lights);
QOS_CALL std::uint32_t lights();

// Register QKernel's module keyboard (qos/modules/keyboard.h)
QOS_CALL bool register_exports();

} // namespace qos::keyboard
