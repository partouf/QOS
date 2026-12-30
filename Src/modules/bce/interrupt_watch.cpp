// Whether a port's interrupts really arrive (interrupt_watch.h)
#include "interrupt_watch.h"

namespace bce::interrupt_watch {

Verdict Watch::look(const std::uint32_t interrupts, const bool has_news)
{
	const bool has_come = interrupts != seen_;
	seen_ = interrupts;
	if (has_come) {
		misses_ = 0;
		return Verdict::FINE;
	}
	if (!has_news) {
		return Verdict::FINE;	// nothing to send one for: says nothing either way
	}
	return ++misses_ < MISSES_ALLOWED ? Verdict::MISSED : Verdict::GIVE_UP;
}

} // namespace bce::interrupt_watch
