// perfstat [-e EVENT,...] PROGRAM ARGUMENTS...: runs the program and says
// what the performance counters of the processors its threads ran on
// counted while it ran, added up and (more than one) each, as Linux's
// perf stat. EVENT: one of Linux's names (cycles, instructions,
// branches, branch-misses, cache-references, cache-misses, ref-cycles),
// or rUUEE, a raw event in hex (unit mask UU, event EE; AMD's event bits
// 8-11 at bits 32-35, as in Linux); :u or :k after it counts ring 3 or
// the kernel only (else both). Without -e: the names but ref-cycles. As
// many get a counter as the processor has free, in the order given. The
// counters belong to the processor, not the program (Docs/Perf.md): on a
// shared one they count what the other programs there did meanwhile too,
// perfstat's own waiting among them. Exits with the program's exit code;
// 1 if it didn't run or nothing could be counted, 2 for a wrong -e.
#include "qos/modules/cpus.h"
#include "qos/modules/perf.h"
#include "qos/modules/programs.h"
#include "qos/runtime/clock.h"
#include "qos/runtime/environment.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/stream.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace perfstat::detail {

struct Named {
	std::string_view name;
	std::uint64_t amd;	// the event (and unit mask) on AMD, as Linux's perf maps the name; NO_EVENT: none
	std::uint64_t intel;
};

constexpr std::uint64_t NO_EVENT = 0xFFFFFFFFFFFFFFFF;

constexpr Named NAMED[] = {
	{"cycles", 0x0076, 0x003C},
	{"instructions", 0x00C0, 0x00C0},
	{"branches", 0x00C2, 0x00C4},
	{"branch-misses", 0x00C3, 0x00C5},
	{"cache-references", 0x077D, 0x4F2E},
	{"cache-misses", 0x077E, 0x412E},
	{"ref-cycles", NO_EVENT, perf::INTEL_REFERENCE_CYCLES},
};
constexpr std::string_view DEFAULT_EVENTS = "cycles,instructions,branches,branch-misses,cache-references,cache-misses";

// One event to count, as given
struct Event {
	std::string name;
	std::uint64_t selection;
};

constexpr std::uint32_t WAIT_MICROSECONDS = 1000;	// between two looks at the program
constexpr std::uint32_t FAILED = 1;
constexpr std::uint32_t WRONG_EVENT = 2;

// One EVENT of -e as a selection for perf::claim_all, or why not
std::expected<std::uint64_t, std::string> selection_of(const std::string_view given, const perf::Vendor vendor)
{
	auto name = given;
	auto rings = perf::COUNT_USER | perf::COUNT_KERNEL;
	if (name.ends_with(":u")) {
		rings = perf::COUNT_USER;
		name.remove_suffix(2);
	} else if (name.ends_with(":k")) {
		rings = perf::COUNT_KERNEL;
		name.remove_suffix(2);
	}
	for (const auto &named : NAMED) {
		if (named.name == name) {
			const auto event = vendor == perf::Vendor::AMD ? named.amd : named.intel;
			if (event == NO_EVENT) {
				return std::unexpected{"not on this processor"};
			}
			return event | rings;
		}
	}
	if (name.size() > 1 && name[0] == 'r') {
		std::uint64_t raw = 0;
		const auto digits = name.substr(1);
		const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), raw, 16);
		const auto fields = perf::EVENT | perf::UNIT_MASK | perf::EDGE | perf::INVERT | perf::COUNTER_MASK
			| (vendor == perf::Vendor::AMD ? perf::AMD_EVENT_HIGH : 0);
		if (error != std::errc{} || end != digits.data() + digits.size() || (raw & ~fields) != 0) {
			return std::unexpected{"not a raw event of this processor (rUUEE: unit mask, event, in hex)"};
		}
		return raw | rings;
	}
	return std::unexpected{"unknown (cycles, instructions, branches, branch-misses, cache-references, cache-misses, ref-cycles, rUUEE; :u or :k after it)"};
}

// -e's list (comma-separated), or a message
std::expected<std::vector<Event>, std::string> events_of(const std::string_view list, const perf::Vendor vendor)
{
	std::vector<Event> events;
	for (std::size_t at = 0; at <= list.size();) {
		const auto comma = list.find(',', at);
		const auto end = comma == std::string_view::npos ? list.size() : comma;
		const auto given = list.substr(at, end - at);
		const auto selection = selection_of(given, vendor);
		if (!selection) {
			return std::unexpected{std::string{given} + ": " + selection.error()};
		}
		events.push_back(Event{std::string{given}, *selection});
		at = end + 1;
	}
	return events;
}

// The count of the event named so (without a ring), NOT_COUNTED if it isn't among them
std::uint64_t count_of(const std::vector<Event> &events, const std::vector<std::uint64_t> &counted, const std::string_view name)
{
	for (std::size_t i = 0; i < events.size(); ++i) {
		if (events[i].name == name) {
			return counted[i];
		}
	}
	return perf::NOT_COUNTED;
}

// 12345678 as "12,345,678"
std::string grouped(const std::uint64_t value)
{
	const auto digits = std::to_string(value);
	std::string text;
	for (std::size_t i = 0; i < digits.size(); ++i) {
		if (i != 0 && (digits.size() - i) % 3 == 0) {
			text += ',';
		}
		text += digits[i];
	}
	return text;
}

// Starts name as sh would: a path as it is, a bare name from $PATH
std::expected<std::uint32_t, qos::run::Result> start(const std::string_view name, const std::span<const std::string_view> arguments)
{
	const auto variable = qos::runtime::environment::variable("PATH");
	if (name.contains('/') || !variable) {
		return qos::runtime::run(qos::runtime::paths::fs_path(name), arguments, qos::run::Sharing::ALLOWED);
	}
	const std::string_view directories{*variable};
	std::expected<std::uint32_t, qos::run::Result> started = std::unexpected{qos::run::Result::NO_FILE};
	for (std::size_t at = 0; at <= directories.size();) {
		const auto colon = directories.find(':', at);
		const auto end = colon == std::string_view::npos ? directories.size() : colon;
		const auto directory = directories.substr(at, end - at);
		started = qos::runtime::run(qos::runtime::paths::fs_path(std::string{directory.empty() ? "." : directory} + "/" + std::string{name}),
			arguments, qos::run::Sharing::ALLOWED);
		if (started || started.error() != qos::run::Result::NO_FILE) {
			return started;
		}
		at = end + 1;
	}
	return started;
}

// The processors the program's threads ran on (programs::processors)
std::vector<std::uint32_t> processors_of(const std::uint32_t program)
{
	std::vector<char> ran(cpus::count());
	std::vector<std::uint32_t> found;
	if (programs::processors(program, ran)) {
		for (std::uint32_t cpu = 0; cpu < ran.size(); ++cpu) {
			if (ran[cpu] != 0) {
				found.push_back(cpu);
			}
		}
	}
	return found;
}

std::uint32_t wait_for(const std::uint32_t program)
{
	for (;;) {
		const auto status = qos::runtime::status(program);
		if (status.status == qos::run::Status::ENDED) {
			return status.exit_code;
		}
		if (status.status == qos::run::Status::NO_PROGRAM) {
			return FAILED;
		}
		qos::runtime::rest(WAIT_MICROSECONDS);
	}
}

std::string share_of(const std::uint64_t part, const std::uint64_t whole, const std::string_view of)
{
	if (whole == 0 || whole == perf::NOT_COUNTED) {
		return {};
	}
	const auto tenths = part * 1000 / whole;
	return std::string{"  ("} + std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + "% of " + std::string{of} + ")";
}

// The counts of one processor, or added up over several: an event not
// counted on some of them (is_partial) adds what the others counted
struct Counts {
	std::vector<std::uint64_t> counted;
	std::vector<bool> is_partial;
};

void report(const std::vector<Event> &events, const Counts &counts)
{
	auto &err = qos::runtime::stream::err();
	const auto &counted = counts.counted;
	for (std::size_t i = 0; i < counted.size(); ++i) {
		if (counted[i] == perf::NOT_COUNTED) {
			qos::runtime::println(err, "{:>20}  {}  (no counter free)", "not counted", events[i].name);
			continue;
		}
		std::string note;
		const auto cycles = count_of(events, counted, "cycles");
		if (events[i].name == "instructions" && cycles != perf::NOT_COUNTED && cycles != 0) {
			const auto hundredths = counted[i] * 100 / cycles;
			note = "  (" + std::to_string(hundredths / 100) + "." + (hundredths % 100 < 10 ? "0" : "") + std::to_string(hundredths % 100) + " per cycle)";
		} else if (events[i].name == "branch-misses") {
			note = share_of(counted[i], count_of(events, counted, "branches"), "branches");
		} else if (events[i].name == "cache-misses") {
			note = share_of(counted[i], count_of(events, counted, "cache-references"), "references");
		}
		if (counts.is_partial[i]) {
			note += "  (no counter free on some processors)";
		}
		qos::runtime::println(err, "{:>20}  {}{}", grouped(counted[i]), events[i].name, note);
	}
}

void report_elapsed(const std::chrono::nanoseconds elapsed)
{
	const auto microseconds = elapsed.count() / 1000;
	qos::runtime::println(qos::runtime::stream::err(), "{:>20}  elapsed", std::to_string(microseconds / 1000) + "." +
		std::string(microseconds % 1000 < 100 ? (microseconds % 1000 < 10 ? "00" : "0") : "") + std::to_string(microseconds % 1000) + " ms");
}

// What processor cpu counted between the two readings (out[cpu * events + i])
Counts counts_on(const std::uint32_t cpu, const std::vector<std::uint64_t> &before, const std::vector<std::uint64_t> &after,
	const std::size_t events, const std::uint64_t counter_mask)
{
	Counts counts;
	for (std::size_t i = 0; i < events; ++i) {
		const auto first = before[cpu * events + i];
		const auto last = after[cpu * events + i];
		counts.counted.push_back(first == perf::NOT_COUNTED || last == perf::NOT_COUNTED ? perf::NOT_COUNTED : (last - first) & counter_mask);
		counts.is_partial.push_back(false);
	}
	return counts;
}

Counts added_up(const std::vector<Counts> &each)
{
	Counts total = each.front();
	for (std::size_t n = 1; n < each.size(); ++n) {
		for (std::size_t i = 0; i < total.counted.size(); ++i) {
			const auto value = each[n].counted[i];
			if (value == perf::NOT_COUNTED || total.counted[i] == perf::NOT_COUNTED) {
				total.is_partial[i] = total.is_partial[i] || value != total.counted[i];
				total.counted[i] = value == perf::NOT_COUNTED ? total.counted[i] : value;
				continue;
			}
			total.counted[i] += value;
		}
	}
	return total;
}

} // namespace perfstat::detail

int main()
{
	namespace detail = perfstat::detail;
	auto &err = qos::runtime::stream::err();
	const auto all = qos::runtime::arguments();
	const bool has_list = !all.empty() && all[0] == "-e";
	const std::vector<std::string_view> arguments{all.begin() + (has_list ? std::min<std::ptrdiff_t>(2, all.size()) : 0), all.end()};
	if (arguments.empty() || arguments[0].empty()) {
		qos::runtime::println(err, "usage: perfstat [-e EVENT,...] PROGRAM [ARGUMENTS...]");
		return detail::FAILED;
	}
	perf::Info info{};
	if (!perf::info(info) || info.vendor == perf::Vendor::NONE) {
		qos::runtime::println(err, "perfstat: this processor has no counters the module perf knows");
		return detail::FAILED;
	}
	const auto events = detail::events_of(has_list ? all[1] : detail::DEFAULT_EVENTS, info.vendor);
	if (!events) {
		qos::runtime::println(err, "perfstat: {}", events.error());
		return detail::WRONG_EVENT;
	}
	std::vector<std::uint64_t> selections;
	for (const auto &event : *events) {
		selections.push_back(event.selection);
		static_cast<void>(perf::claim_all(event.selection));	// the ones set up at boot are shared
	}
	const auto cores = cpus::count();
	std::vector<std::uint64_t> before(cores * selections.size());
	std::vector<std::uint64_t> after(before.size());
	if (!perf::read_all(selections, before)) {
		qos::runtime::println(err, "perfstat: the counters couldn't be read on every processor");
		return detail::FAILED;
	}
	const auto started_at = qos::runtime::clock::monotonic();
	const auto program = detail::start(arguments[0], std::span{arguments}.subspan(1));
	if (!program) {
		qos::runtime::println(err, "perfstat: {}: {}", arguments[0], qos::runtime::describe(program.error()));
		return detail::FAILED;
	}
	const auto exit_code = detail::wait_for(*program);
	const auto ended_at = qos::runtime::clock::monotonic();
	const bool is_read = perf::read_all(selections, after);
	for (const auto selection : selections) {
		static_cast<void>(perf::release_all(selection));
	}
	const auto ran_on = detail::processors_of(*program);
	if (!is_read || ran_on.empty()) {
		qos::runtime::println(err, "perfstat: {} ended ({}), but its counters couldn't be read", arguments[0], exit_code);
		return static_cast<int>(exit_code);
	}
	const auto counter_mask = (std::uint64_t{1} << info.general_bits) - 1;	// a counter may wrap around once
	std::vector<detail::Counts> each;
	std::string where;
	bool is_any_shared = false;
	for (const auto cpu : ran_on) {
		each.push_back(detail::counts_on(cpu, before, after, selections.size(), counter_mask));
		where += (where.empty() ? "" : ", ") + std::to_string(cpu) + (cpus::is_shared(cpu) ? " (shared)" : "");
		is_any_shared = is_any_shared || cpus::is_shared(cpu);
	}
	qos::runtime::println(err, "\nperfstat: {}, exit code {}, on processor{} {}{}", arguments[0], exit_code, ran_on.size() > 1 ? "s" : "",
		where, is_any_shared ? ": a shared one's counts include the other programs there" : "");
	detail::report(*events, detail::added_up(each));
	detail::report_elapsed(started_at && ended_at ? *ended_at - *started_at : std::chrono::nanoseconds{0});
	for (std::size_t n = 0; ran_on.size() > 1 && n < ran_on.size(); ++n) {
		qos::runtime::println(err, "processor {}:", ran_on[n]);
		detail::report(*events, each[n]);
	}
	return static_cast<int>(exit_code);
}
