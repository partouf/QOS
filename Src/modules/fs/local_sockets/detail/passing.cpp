// Things passed over a stream (see passing.h)
#include "local_sockets/detail/passing.h"

#include "qos/memory.h"
#include "qos/spinlock.h"
#include "qos/modules/events.h"
#include "qos/modules/programs.h"
#include "qos/modules/threads.h"
#include "qos/modules/uptime.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fs::local_sockets::detail {

// A thing on its way that won't arrive: a stream or listener loses the
// hold it had on its way (a memory token is no reference)
void let_go_in_flight(const Passed &thing)
{
	if (thing.kind == PassedKind::STREAM) {
		let_go(What::STREAM, thing.number, 1);
	} else if (thing.kind == PassedKind::LISTENER) {
		let_go(What::LISTENER, thing.number, 1);
	}
}

// Taken out one at a time: letting go may close other streams, whose
// passed things go the same way (never this ring's: a stream doesn't pass
// over its own connection)
void drop_passed(Ring &ring)
{
	while (!ring.passed.empty()) {
		const auto entry = ring.passed.front();
		ring.passed.erase(ring.passed.begin());
		let_go_in_flight(entry.thing);
	}
}

// Whether program may pass thing over the stream with entry index
bool is_passable(const std::uint32_t program, const Passed &thing, const std::uint32_t index)
{
	std::uint32_t side = 0;
	switch (thing.kind) {
	case PassedKind::MEMORY:
		return true;
	case PassedKind::STREAM:
		return connection_of(thing.number, side) != nullptr && (thing.number >> 1 & INDEX_MASK) != index
			&& held(program, What::STREAM, thing.number) != nullptr;
	case PassedKind::LISTENER:
		return listener_of(thing.number) != nullptr && held(program, What::LISTENER, thing.number) != nullptr;
	}
	return false;
}

// One hold more for program (a passed stream or listener arrived: the hold
// it had on its way becomes program's); holds has room for one
void hold_arrived(const std::uint32_t program, const What what, const std::uint32_t number)
{
	if (auto *const entry = held(program, what, number)) {
		++entry->count;
	} else {
		holds.push_back({program, what, number, 1});
	}
}

} // namespace fs::local_sockets::detail
