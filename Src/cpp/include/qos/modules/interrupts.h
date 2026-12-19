#pragma once

// The interface of QKernel's module interrupts (Src/cpp/kernel/
// interrupts_module.cpp, kernel side qos/kernel/device_interrupts.h): a
// device's interrupt for a driver, sent as a message (MSI) to the boot
// processor. Plain C++: it needs nothing from QOS. Modules only.
//
//   interrupts::Message message;
//   if (interrupts::attach(on_interrupt, argument, message)) {	// void on_interrupt(std::uintptr_t argument)
//       pci::enable_msi(device, message.address, message.data);	// then the card's own interrupt mask
//   }

#include <cstdint>
#include <span>

namespace interrupts {

// What the device writes for its interrupt (into its MSI capability)
struct Message {
	std::uint64_t address;
	std::uint32_t data;
	std::uint32_t vector;	// for detach
};
static_assert(sizeof(Message) == 16);

// A driver's function for its device's interrupt: exports take numbers, so
// its address goes as one (the overload below)
using Handler = void (*)(std::uintptr_t argument);

// interrupts::attach(function, argument, message) -> whether a vector was
// free: from now on its interrupt runs function(argument) (a Handler's
// address) on the boot
// processor, in the interrupt, interrupts off: short (acknowledge the
// device), never waiting, locks only with qos::SpinLock::Hold. After it
// the boot processor runs the modules' background work at once
// (uptime::in_background): the work goes there. message (exactly
// sizeof(Message) bytes): what the device sends. Call the overload below.
[[nodiscard]] bool attach(std::uintptr_t function, std::uintptr_t argument, std::span<char> message);

[[nodiscard]] inline bool attach(const Handler handler, const std::uintptr_t argument, Message &message)
{
	return interrupts::attach(reinterpret_cast<std::uintptr_t>(handler), argument,
		std::span<char>{reinterpret_cast<char *>(&message), sizeof(message)});
}

// interrupts::detach(vector) -> whether it was attached: the vector is free
// again (switch the device's interrupt off first)
bool detach(std::uint32_t vector);

} // namespace interrupts
