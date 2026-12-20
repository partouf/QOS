// Who waits for what (see waiters.h)
#include "calls/waiters.h"
#include "stack.h"

#include "qos/modules/programs.h"
#include "qos/modules/threads.h"
#include "qos/spinlock.h"

#include <cstdint>
#include <span>
#include <vector>

namespace netstack::waiters::detail {

struct Entry {
	std::uint32_t program;
	std::uint32_t thread;
	Object object;
};

std::vector<Entry> *entries;	// made by the first record()
qos::SpinLock lock;		// entries

} // namespace netstack::waiters::detail

namespace netstack::waiters {

void changed(const Object object)
{
	namespace detail = netstack::waiters::detail;
	const qos::SpinLock::Hold hold{detail::lock};
	if (detail::entries == nullptr) {
		return;
	}
	for (const auto &entry : *detail::entries) {
		if (entry.object == object) {
			static_cast<void>(threads::wake(entry.program, entry.thread));
		}
	}
}

bool record(const std::span<const Object> objects)
{
	namespace detail = netstack::waiters::detail;
	const auto program = programs::current();
	const auto thread = threads::self();
	for (;;) {
		std::size_t needed = 0;
		{
			const qos::SpinLock::Hold hold{detail::lock};
			if (detail::entries != nullptr && detail::entries->size() + objects.size() <= detail::entries->capacity()) {
				for (const auto &object : objects) {
					detail::entries->push_back({program, thread, object});	// no allocation: there is room
				}
				return true;
			}
			needed = (detail::entries != nullptr ? detail::entries->size() : 0) + objects.size();
		}
		// more room, made outside the lock (the heap has its own); the old
		// table is freed outside it too
		auto *bigger = new std::vector<detail::Entry>;
		if (bigger == nullptr) {
			return false;
		}
		bigger->reserve(needed * 2);
		{
			const qos::SpinLock::Hold hold{detail::lock};
			// (only if what is there now fits: assign() allocates nothing then)
			if (detail::entries == nullptr
				|| (detail::entries->capacity() < bigger->capacity() && detail::entries->size() <= bigger->capacity())) {
				if (detail::entries != nullptr) {
					bigger->assign(detail::entries->begin(), detail::entries->end());
				}
				std::swap(detail::entries, bigger);
			}
		}
		delete bigger;	// the old table, or the new one if another flow grew it meanwhile
	}
}

void forget()
{
	namespace detail = netstack::waiters::detail;
	const auto program = programs::current();
	const auto thread = threads::self();
	const qos::SpinLock::Hold hold{detail::lock};
	if (detail::entries == nullptr) {
		return;
	}
	std::erase_if(*detail::entries, [&](const detail::Entry &entry) {
		return entry.program == program && entry.thread == thread;
	});
}

bool must_poll()
{
	const auto present = stack::interfaces().present();
	for (std::uint32_t i = 0; i < present.count; ++i) {
		if (present.interfaces[i]->device().is_polled()) {
			return true;
		}
	}
	return false;
}

} // namespace netstack::waiters
