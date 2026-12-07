#pragma once

// Free ports for whoever binds or connects without naming one: IANA's
// dynamic ports (49152 and up), handed out in turn, so a port just given
// back isn't the next one taken. UDP's bindings and TCP's connections each
// have one, over their own port space. Not locked: its owner locks it. A
// template (the owner says what is taken), so defined here.
//
//   const auto port = allocator.next([&](std::uint16_t port) { return is_taken(port); }, CAPACITY + 1);

#include <cstdint>

namespace netstack {

class PortAllocator {
public:
	static constexpr std::uint16_t FIRST = 49152;

	// The next port is_taken says is free, trying at most tries ports; 0 if
	// none of them is
	template <typename IsTaken>
	std::uint16_t next(const IsTaken &is_taken, const std::uint32_t tries)
	{
		for (std::uint32_t i = 0; i < tries; ++i) {
			const auto port = next_;
			next_ = next_ == 0xFFFF ? FIRST : static_cast<std::uint16_t>(next_ + 1);
			if (!is_taken(port)) {
				return port;
			}
		}
		return 0;
	}

private:
	std::uint16_t next_ = FIRST;
};

} // namespace netstack
