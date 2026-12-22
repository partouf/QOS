// Which counter of which processor counts what for whom (claims.h)
#include "claims.h"
#include "counters.h"

#include "qos/spinlock.h"
#include "qos/modules/cpus.h"
#include "qos/modules/debug.h"
#include "qos/modules/events.h"
#include "qos/modules/perf.h"
#include "qos/modules/programs.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace perf::claims::detail {

struct Counter {
	std::uint32_t number;		// rdpmc's
	std::uint64_t selection;	// what it counts, while it has holders or is_kept
	bool is_kept;			// set up at boot: counts the same for good
	std::vector<std::uint32_t> holders;	// programs, once per claim
};

// Each processor's counters, by its number
std::vector<std::vector<Counter>> processors;
qos::SpinLock lock;	// processors and what is in them
std::uint32_t ended_mailbox = events::NONE;	// programs::TOPIC

std::vector<Counter> counters_of_one(const Info &info)
{
	std::vector<Counter> counters;
	for (std::uint32_t i = 0; i < info.general_count; ++i) {
		counters.push_back(Counter{i, 0, false, {}});
	}
	if (info.vendor == Vendor::AMD) {
		counters[0].selection = counters::AMD_CYCLES;
		counters[0].is_kept = true;
		counters[1].selection = counters::AMD_INSTRUCTIONS;
		counters[1].is_kept = true;
	} else {
		const std::uint64_t fixed[] = {counters::INTEL_INSTRUCTIONS, counters::INTEL_CYCLES, counters::INTEL_REFERENCE};
		for (std::uint32_t i = 0; i < sizeof(fixed) / sizeof(fixed[0]); ++i) {
			counters.push_back(Counter{counters::INTEL_FIXED + i, fixed[i], true, {}});
		}
	}
	return counters;
}

bool is_valid(const std::uint64_t selection, const Vendor vendor)
{
	const std::uint64_t fields = EVENT | UNIT_MASK | COUNT_USER | COUNT_KERNEL | EDGE | INVERT | COUNTER_MASK
		| (vendor == Vendor::AMD ? AMD_EVENT_HIGH : 0);
	return (selection & ~fields) == 0 && (selection & (COUNT_USER | COUNT_KERNEL)) != 0;
}

// Under lock
void forget_ended()
{
	if (ended_mailbox == events::NONE) {
		return;
	}
	events::Event event{};
	while (events::receive(ended_mailbox, event)) {
		if (event.kind != programs::ENDED) {
			continue;
		}
		for (auto &counters : processors) {
			for (auto &counter : counters) {
				std::erase(counter.holders, event.key);
			}
		}
	}
}

bool is_in_use(const Counter &counter)
{
	return counter.is_kept || !counter.holders.empty();
}

} // namespace perf::claims::detail

namespace perf::claims {

void start()
{
	const auto &info = counters::found();
	if (info.vendor == Vendor::NONE) {
		return;
	}
	for (std::uint32_t i = 0; i < cpus::count(); ++i) {
		detail::processors.push_back(detail::counters_of_one(info));
	}
	detail::ended_mailbox = events::new_mailbox();
	if (detail::ended_mailbox == events::NONE
		|| events::subscribe(detail::ended_mailbox, events::find_topic(programs::TOPIC), events::ANY) == events::NONE) {
		debug::print("perf: not told when programs end: their counters stay claimed\n");
	}
}

std::uint32_t claim(const std::uint64_t selection)
{
	const auto vendor = counters::found().vendor;
	const auto cpu = cpus::current();
	if (vendor == Vendor::NONE || !detail::is_valid(selection, vendor)) {
		return NO_COUNTER;
	}
	const auto program = programs::current();
	const qos::SpinLock::Hold hold{detail::lock};
	detail::forget_ended();
	if (cpu >= detail::processors.size()) {
		return NO_COUNTER;
	}
	auto &counters = detail::processors[cpu];
	const auto same = std::ranges::find_if(counters,
		[selection](const detail::Counter &counter) { return detail::is_in_use(counter) && counter.selection == selection; });
	if (same != counters.end()) {
		same->holders.push_back(program);
		return same->number;
	}
	// Intel: event 0 is no event, the reference cycles are only the fixed counter's
	if (vendor == Vendor::INTEL && (selection & EVENT) == 0) {
		return NO_COUNTER;
	}
	const auto free = std::ranges::find_if(counters, [](const detail::Counter &counter) { return !detail::is_in_use(counter); });
	if (free == counters.end()) {
		return NO_COUNTER;
	}
	counters::count_here(free->number, selection);
	free->selection = selection;
	free->holders.push_back(program);
	return free->number;
}

bool release(const std::uint32_t cpu, const std::uint32_t counter)
{
	const auto program = programs::current();
	const qos::SpinLock::Hold hold{detail::lock};
	detail::forget_ended();
	if (cpu >= detail::processors.size()) {
		return false;
	}
	auto &counters = detail::processors[cpu];
	const auto found = std::ranges::find(counters, counter, &detail::Counter::number);
	if (found == counters.end()) {
		return false;
	}
	const auto holder = std::ranges::find(found->holders, program);
	if (holder == found->holders.end()) {
		return false;
	}
	found->holders.erase(holder);
	return true;
}

} // namespace perf::claims
