#pragma once

// Devices' interrupts for modules (QKernel's module interrupts,
// qos/modules/interrupts.h; Src/cpp/kernel/interrupts/device_interrupts.cpp): the
// vectors FIRST_VECTOR .. FIRST_VECTOR + COUNT - 1, each given to one
// handler, a module's function. A device sends its interrupt as a message
// (MSI: an address and a value it writes, which the local APIC takes as
// the vector) to the boot processor, where the handler runs in the
// interrupt, interrupts off: short, never waiting. After it the boot
// processor runs its background work (tick_functions::run_background)
// without waiting for the next tick: the work the interrupt stands for
// goes there.

#include "qos/qos.h"

#include <cstdint>

namespace qos::device_interrupts {

constexpr std::uint8_t FIRST_VECTOR = 0x58;	// after the I/O APIC's 24 (0x40-0x57)
constexpr std::uint32_t COUNT = 32;		// 0x58-0x77 (irq.inc has their stubs)

using Handler = void (*)(std::uintptr_t argument);

// The MSI message that sends vector to the boot processor
struct Message {
	std::uint64_t address;
	std::uint32_t data;
};

// A free vector for handler(argument) from now on; 0 if none is free
QOS_CALL std::uint8_t attach(Handler handler, std::uintptr_t argument);

// The vector free again (its device must not send any more); false if it
// wasn't attached
QOS_CALL bool detach(std::uint8_t vector);

// The message for vector, to the boot processor
QOS_CALL Message message_for(std::uint8_t vector);

// Whether vector is one of these
constexpr bool is_device_vector(const std::uint32_t vector)
{
	return vector >= FIRST_VECTOR && vector < FIRST_VECTOR + COUNT;
}

// The interrupt on vector (irq.cpp): its handler, the end of the interrupt,
// the background work asked for (one without a handler is only ended)
QOS_CALL void handle(std::uint8_t vector);

// QKernel's module interrupts (interrupts_module.cpp)
QOS_CALL bool register_exports();

} // namespace qos::device_interrupts
