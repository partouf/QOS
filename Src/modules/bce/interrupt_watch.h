#pragma once
// Whether a port's interrupts really arrive (interrupt_watch.cpp): asked
// at every look, a few times a second. Pure (host test bce_interrupts).

#include <cstdint>

namespace bce::interrupt_watch {

enum class Verdict : std::uint8_t {
	FINE,
	MISSED,	// the chip had news and sent no interrupt: arm it again
	GIVE_UP,	// too often in a row: poll from now on
};

constexpr std::uint32_t MISSES_ALLOWED = 4;	// in a row, a second in all

class Watch {
public:
	// interrupts: how many came so far; has_news: whether the chip wrote its
	// status block since the last one that was acknowledged
	Verdict look(std::uint32_t interrupts, bool has_news);

private:
	std::uint32_t seen_ = 0;
	std::uint32_t misses_ = 0;
};

} // namespace bce::interrupt_watch
