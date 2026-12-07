// perftest [COUNT]: what things cost, measured with the performance
// counters (the module perf, qos/runtime/perf_counters.h; Docs/Perf.md,
// milestone 3): each is done COUNT times (default 1000000) and the
// instructions, core cycles, reference cycles and nanoseconds per call
// are printed (rings 0 and 3 together: a call's kernel side included).
// Exits with 1 without counters, 2 for bad arguments.
#include "qos/modules/testmod.h"
#include "qos/runtime/module_call.h"
#include "qos/runtime/perf_counters.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"
#include "qos/runtime/system_call.h"

#include <charconv>
#include <cstdint>
#include <string_view>
#include <time.h>

namespace perftest::detail {

constexpr std::uint32_t DEFAULT_COUNT = 1000000;

std::uint64_t monotonic_nanoseconds()
{
	timespec now{};
	clock_gettime(CLOCK_MONOTONIC, &now);
	return static_cast<std::uint64_t>(now.tv_sec) * 1000000000u + static_cast<std::uint64_t>(now.tv_nsec);
}

// Does work count times and prints what one costs
template <typename Work>
void measure(const qos::runtime::PerfCounters &counters, const std::string_view name, const std::uint32_t count,
	const Work &work)
{
	const auto start = monotonic_nanoseconds();
	const auto before = counters.read();
	for (std::uint32_t i = 0; i < count; ++i) {
		work();
	}
	const auto spent = counters.read() - before;
	const auto nanoseconds = monotonic_nanoseconds() - start;
	const auto per = [count](const std::uint64_t total) { return static_cast<double>(total) / count; };
	qos::runtime::println("{:<30} {:9.1f} {:9.1f} {:9.1f} {:9.1f}", name, per(spent.instructions), per(spent.cycles),
		per(spent.reference_cycles), per(nanoseconds));
}

} // namespace perftest::detail

int main()
{
	namespace detail = perftest::detail;
	using namespace std::literals;
	const auto arguments = qos::runtime::arguments();
	std::uint32_t count = detail::DEFAULT_COUNT;
	if (arguments.size() > 1 || (arguments.size() == 1 && std::from_chars(arguments[0].data(),
		arguments[0].data() + arguments[0].size(), count).ec != std::errc{}) || count == 0) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: perftest [COUNT]");
		return 2;
	}
	const qos::runtime::PerfCounters counters;
	if (!counters.available()) {
		qos::runtime::println(qos::runtime::stream::err(), "perftest: no counters (the module perf found none)");
		return 1;
	}
	const auto add = qos::runtime::lookup_export("_ZN7testmod3addEjj"sv);
	volatile std::uint32_t sink = 0;
	qos::runtime::println("perftest: {} counters, {} times each, per call:", counters.vendor(), count);
	qos::runtime::println("{:<30} {:>9} {:>9} {:>9} {:>9}", "", "instr.", "cycles", "ref.cyc.", "ns");
	detail::measure(counters, "empty loop"sv, count, [] { asm volatile(""); });
	detail::measure(counters, "reading the counters"sv, count, [&] { sink = static_cast<std::uint32_t>(counters.read().cycles); });
	detail::measure(counters, "system call PROGRAM"sv, count, [&] { sink = qos::runtime::system_call(qos::syscall::PROGRAM); });
	detail::measure(counters, "system call CLOCK"sv, count, [&] { sink = static_cast<std::uint32_t>(detail::monotonic_nanoseconds()); });
	detail::measure(counters, "module call testmod::add"sv, count, [&] { sink = testmod::add(2, 3); });
	detail::measure(counters, "module call by Id"sv, count,
		[&] { sink = qos::runtime::call<decltype(testmod::add)>(add, 2u, 3u); });
	return 0;
}
