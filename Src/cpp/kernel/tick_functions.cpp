// The functions run on every tick (see qos/kernel/tick_functions.h)
#include "qos/kernel/tick_functions.h"
#include "qos/spinlock.h"

#include <cstdint>

namespace qos::tick_functions::detail {

struct Entry {
	Function function;
	std::uintptr_t argument;
};

Entry entries[MAX];
std::uint32_t count;	// entries filled: written after the entry, read before
qos::SpinLock adding;

} // namespace qos::tick_functions::detail

namespace qos::tick_functions {

QOS_CALL bool add(const Function function, const std::uintptr_t argument)
{
	const qos::SpinLock::Hold hold{detail::adding};
	const auto index = detail::count;
	if (index == MAX) {
		return false;
	}
	detail::entries[index] = detail::Entry{function, argument};
	__atomic_store_n(&detail::count, index + 1, __ATOMIC_RELEASE);
	return true;
}

QOS_CALL void run_all()
{
	const auto filled = __atomic_load_n(&detail::count, __ATOMIC_ACQUIRE);
	for (std::uint32_t i = 0; i < filled; ++i) {
		detail::entries[i].function(detail::entries[i].argument);
	}
}

} // namespace qos::tick_functions
