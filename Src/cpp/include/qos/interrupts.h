#pragma once

// Interrupts off for a scope (ring 0: QKernel, modules, stage 2; cli in
// ring 3 faults): for code an interrupt handler may also run, such as the event system (the keyboard publishes from its
// handler). Restores the interrupt flag as it was, so it nests and is
// harmless where interrupts are off already (system calls, handlers).
//
//   {
//       const qos::interrupts::Off off;
//       ... no interrupt can come in here ...
//   }

#include <cstdint>

namespace qos::interrupts {

class Off {
public:
	Off() { asm volatile("pushf; pop %0; cli" : "=r"(flags_) : : "memory"); }
	~Off()
	{
		if ((flags_ & IF) != 0) {
			asm volatile("sti" : : : "memory");
		}
	}
	Off(const Off &) = delete;
	Off &operator=(const Off &) = delete;

private:
	static constexpr std::uint32_t IF = 1u << 9;
	std::uintptr_t flags_;	// pushf pushes 4 bytes in 32-bit code, 8 in 64-bit
};

} // namespace qos::interrupts
