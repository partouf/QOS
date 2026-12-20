// The functions run on every tick (see qos/kernel/tick_functions.h)
#include "qos/kernel/tick_functions.h"
#include "qos/spinlock.h"

#include <cstdint>

namespace qos::tick_functions::detail {

struct Entry {
	Function function;
	std::uintptr_t argument;
};

struct Entries {
	Entry entries[MAX];
	std::uint32_t count;	// entries filled: written after the entry, read before
};

Entries in_interrupt;
Entries in_background;
std::uint32_t is_background_asked = 0;	// only atomically
qos::SpinLock adding;

bool add(Entries &list, const Function function, const std::uintptr_t argument)
{
	const qos::SpinLock::Hold hold{adding};
	const auto index = list.count;
	if (index == MAX) {
		return false;
	}
	list.entries[index] = Entry{function, argument};
	__atomic_store_n(&list.count, index + 1, __ATOMIC_RELEASE);
	return true;
}

void run(const Entries &list)
{
	const auto filled = __atomic_load_n(&list.count, __ATOMIC_ACQUIRE);
	for (std::uint32_t i = 0; i < filled; ++i) {
		list.entries[i].function(list.entries[i].argument);
	}
}

} // namespace qos::tick_functions::detail

namespace qos::tick_functions {

QOS_CALL bool add(const Function function, const std::uintptr_t argument)
{
	return detail::add(detail::in_interrupt, function, argument);
}

QOS_CALL void run_all()
{
	detail::run(detail::in_interrupt);
}

QOS_CALL bool add_background(const Function function, const std::uintptr_t argument)
{
	return detail::add(detail::in_background, function, argument);
}

QOS_CALL void run_background()
{
	detail::run(detail::in_background);
}

QOS_CALL void ask_for_background()
{
	__atomic_store_n(&detail::is_background_asked, 1u, __ATOMIC_RELEASE);
}

QOS_CALL bool take_background_asked()
{
	return __atomic_exchange_n(&detail::is_background_asked, 0u, __ATOMIC_ACQ_REL) != 0;
}

} // namespace qos::tick_functions
