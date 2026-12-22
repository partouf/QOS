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
#include <cstddef>
#include <cstdint>
#include <span>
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

// A counter of the calling processor for program (claim, and claim_all's
// function on every core)
std::uint32_t claim_here(const std::uint64_t selection, const std::uint32_t program)
{
	const auto vendor = counters::found().vendor;
	const auto cpu = cpus::current();
	if (vendor == Vendor::NONE || !counters::is_set_up(cpu) || !is_valid(selection, vendor)) {
		return NO_COUNTER;
	}
	const qos::SpinLock::Hold hold{lock};
	forget_ended();
	if (cpu >= processors.size()) {
		return NO_COUNTER;
	}
	auto &counters = processors[cpu];
	const auto same = std::ranges::find_if(counters,
		[selection](const Counter &counter) { return is_in_use(counter) && counter.selection == selection; });
	if (same != counters.end()) {
		same->holders.push_back(program);
		return same->number;
	}
	// Intel: event 0 is no event, the reference cycles are only the fixed counter's
	if (vendor == Vendor::INTEL && (selection & EVENT) == 0) {
		return NO_COUNTER;
	}
	const auto free = std::ranges::find_if(counters, [](const Counter &counter) { return !is_in_use(counter); });
	if (free == counters.end()) {
		return NO_COUNTER;
	}
	counters::count_here(free->number, selection);
	free->selection = selection;
	free->holders.push_back(program);
	return free->number;
}

// claim_all's and read_all's work, handed to every core
// (cpus::run_on_all); on the heap, and kept for good when a core didn't
// answer in time: that core may still do it later
struct Job {
	std::uint32_t program;
	std::vector<std::uint64_t> selections;
	std::vector<std::uint64_t> values;	// by core, then by selection
};

// The value of the counter of this processor that counts selection for
// program (one set up at boot or one it claimed), NOT_COUNTED if none
std::uint64_t read_here(const std::vector<Counter> &counters, const std::uint64_t selection, const std::uint32_t program)
{
	const auto found = std::ranges::find_if(counters, [selection, program](const Counter &counter) {
		return counter.selection == selection && (counter.is_kept || std::ranges::contains(counter.holders, program));
	});
	return found == counters.end() ? NOT_COUNTED : __builtin_ia32_rdpmc(static_cast<int>(found->number));
}

// On every core, interrupts off
void claim_on_each(const std::uintptr_t argument)
{
	auto &job = *reinterpret_cast<Job *>(argument);
	const auto cpu = cpus::current();
	if (cpu < cpus::count()) {
		job.values[cpu] = claim_here(job.selections[0], job.program);
	}
}

void read_on_each(const std::uintptr_t argument)
{
	auto &job = *reinterpret_cast<Job *>(argument);
	const auto cpu = cpus::current();
	if (cpu >= cpus::count() || !counters::is_set_up(cpu)) {
		return;
	}
	const qos::SpinLock::Hold hold{lock};
	if (cpu >= processors.size()) {
		return;
	}
	for (std::size_t i = 0; i < job.selections.size(); ++i) {
		job.values[cpu * job.selections.size() + i] = read_here(processors[cpu], job.selections[i], job.program);
	}
}

using OnEachCore = void (*)(std::uintptr_t);

// Runs function with job on every core: whether every one did (job's values
// are then complete); else the job must stay, for the core that may still
// run it later
bool run_on_every_core(const OnEachCore function, Job &job)
{
	if (cpus::run_on_all(reinterpret_cast<std::uintptr_t>(function), reinterpret_cast<std::uintptr_t>(&job)) == cpus::count()) {
		return true;
	}
	debug::print("perf: a core didn't answer in time\n");
	return false;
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
	return detail::claim_here(selection, programs::current());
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

std::uint32_t claim_all(const std::uint64_t selection)
{
	auto *job = new detail::Job{programs::current(), {selection}, std::vector<std::uint64_t>(cpus::count(), NO_COUNTER)};
	if (!detail::run_on_every_core(detail::claim_on_each, *job)) {
		return 0;	// what the cores did claim goes when the program ends
	}
	const auto claimed = static_cast<std::uint32_t>(std::ranges::count_if(job->values, [](const std::uint64_t counter) { return counter != NO_COUNTER; }));
	delete job;
	return claimed;
}

bool read_all(const std::span<const std::uint64_t> selections, const std::span<std::uint64_t> out)
{
	if (selections.empty() || out.size() != selections.size() * cpus::count()) {
		return false;
	}
	auto *job = new detail::Job{programs::current(), {selections.begin(), selections.end()},
		std::vector<std::uint64_t>(out.size(), NOT_COUNTED)};
	if (!detail::run_on_every_core(detail::read_on_each, *job)) {
		return false;
	}
	std::ranges::copy(job->values, out.begin());
	delete job;
	return true;
}

std::uint32_t release_all(const std::uint64_t selection)
{
	const auto program = programs::current();
	const qos::SpinLock::Hold hold{detail::lock};
	detail::forget_ended();
	std::uint32_t released = 0;
	for (auto &counters : detail::processors) {
		const auto found = std::ranges::find_if(counters, [selection, program](const detail::Counter &counter) {
			return !counter.is_kept && counter.selection == selection && std::ranges::contains(counter.holders, program);
		});
		if (found != counters.end()) {
			found->holders.erase(std::ranges::find(found->holders, program));
			++released;
		}
	}
	return released;
}

} // namespace perf::claims
