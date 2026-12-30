// Where a new thread goes (see placement.h)
#include "placement.h"

#include "qos/kernel/tasks.h"
#include "qos/kernel/topology.h"

#include <cstdint>

namespace qos::threads::detail {

bool is_same(const std::uint32_t a, const std::uint32_t b)
{
	return a != topology::NONE && a == b;
}

// How near candidate is to near: 3 an SMT sibling, 2 the same L2, 1 the
// same L3, 0 nothing shared
std::uint32_t nearness(const cpu::Cpu &candidate, const cpu::Cpu &near)
{
	const auto &a = candidate.place;
	const auto &b = near.place;
	return a.core_id() == b.core_id() ? 3 : is_same(a.l2_id(), b.l2_id()) ? 2 : is_same(a.l3_id(), b.l3_id()) ? 1 : 0;
}

// The shared core with the fewest tasks that takes more (only that one, if given); nullptr
// if none
cpu::Cpu *least_busy_shared(const cpu::Cpu *only)
{
	cpu::Cpu *best = nullptr;
	for (std::uint32_t i = 1; i < cpu::count(); ++i) {
		auto &core = cpu::get(i);
		if ((only == nullptr || &core == only) && cpu::takes_tasks(core) && core.state == cpu::State::RUNNING
			&& (best == nullptr || tasks::count(core) < tasks::count(*best))) {
			best = &core;
		}
	}
	return best;
}

// Claim a free unshared core: the nearest to near (OFTEN: only one that
// shares something with it, nearest first) or the farthest (RARELY: any,
// farthest first); nullptr if none
cpu::Cpu *claim_core(const cpu::Cpu &near, const ::threads::SharedMemory shared_memory)
{
	constexpr std::uint32_t NEAREST = 3;
	const bool wants_near = shared_memory == ::threads::SharedMemory::OFTEN;
	for (std::uint32_t step = 0; step <= NEAREST; ++step) {
		const auto wanted = wants_near ? NEAREST - step : step;
		if (wants_near && wanted == 0) {
			break;
		}
		for (std::uint32_t i = 1; i < cpu::count(); ++i) {
			auto &core = cpu::get(i);
			if (&core != &near && nearness(core, near) == wanted && cpu::claim(core)) {
				return &core;
			}
		}
	}
	return nullptr;
}

Place place_as_asked(const Request &request, cpu::Cpu &caller)
{
	if (request.work == ::threads::Work::HEAVY) {
		return Place{claim_core(caller, request.shared_memory), false};
	}
	const bool near = request.shared_memory == ::threads::SharedMemory::OFTEN;
	return Place{least_busy_shared(near ? &caller : nullptr), true};	// OFTEN: the caller's own core, if it is shared
}

Place place_anywhere(const Request &request)
{
	auto *own = request.work == ::threads::Work::HEAVY ? cpu::claim_idle(::programs::Sharing::OWN_CORE) : nullptr;
	if (own != nullptr) {
		return Place{own, false};
	}
	auto *shared = least_busy_shared(nullptr);
	if (shared != nullptr) {
		return Place{shared, true};
	}
	return Place{cpu::claim_idle(::programs::Sharing::OWN_CORE), false};
}

} // namespace qos::threads::detail
