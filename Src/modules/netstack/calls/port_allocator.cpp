#include "calls/port_allocator.h"

#include "qos/modules/randomness.h"

#include <x86gprintrin.h>	// __rdtsc

#include <cstdint>
#include <span>

namespace netstack::port_allocator {

std::uint32_t random_start()
{
	std::uint32_t value = 0;
	if (randomness::fill(std::span<char>{reinterpret_cast<char *>(&value), sizeof(value)})) {
		return value;
	}
	return static_cast<std::uint32_t>(__rdtsc());
}

} // namespace netstack::port_allocator
