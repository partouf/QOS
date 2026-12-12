#pragma once

// Free ports for whoever binds or connects without naming one: IANA's
// dynamic ports (49152 and up), searched from a random start each time
// (RFC 6056, algorithm 1), so an off-path attacker can't guess the port of
// a connection or a query. UDP's bindings and TCP's connections each search
// their own port space. The owner takes random_start() before its lock
// (it calls QKernel's module randomness), then searches under the lock.
// A template (the owner says what is taken), so defined here.
//
//   const auto start = port_allocator::random_start();
//   ... lock ...
//   const auto port = port_allocator::next([&](std::uint16_t port) { return is_taken(port); }, CAPACITY + 1, start);

#include <cstdint>

namespace netstack::port_allocator {

constexpr std::uint32_t FIRST = 49152;
constexpr std::uint32_t COUNT = 65536 - FIRST;

// A random word for next(): from QKernel's module randomness, the time
// stamp counter if it has no seed
std::uint32_t random_start();

// The first port from start (taken modulo the dynamic ports) on that
// is_taken says is free, trying at most tries ports; 0 if none of them is
template <typename IsTaken>
std::uint16_t next(const IsTaken &is_taken, const std::uint32_t tries, const std::uint32_t start)
{
	for (std::uint32_t i = 0; i < tries && i < COUNT; ++i) {
		const auto port = static_cast<std::uint16_t>(FIRST + (start + i) % COUNT);
		if (!is_taken(port)) {
			return port;
		}
	}
	return 0;
}

} // namespace netstack::port_allocator
