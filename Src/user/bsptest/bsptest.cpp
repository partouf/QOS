// bsptest [SECONDS]: system calls that are carried out on the boot processor
// and ones that stay on the caller's core (Docs/StartingPrograms.md, "Which
// calls stay on the caller's core"), each made again and again for SECONDS
// (default 3): how long one takes, and how busy the boot processor (CPU 0)
// is meanwhile. Only calls that change nothing. In between the other
// programs of a shared core get their turn, so bin/ftasklist shows it live.
// Exits with the number of calls for which CPU 0 was busy though they stay,
// or wasn't though they go there; 99 for bad arguments.
#include "qos/abi/limits.h"
#include "qos/abi/syscall.h"
#include "qos/modules/cpus.h"
#include "qos/modules/events.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"
#include "qos/runtime/system_call.h"

#include <charconv>
#include <cstdint>
#include <string_view>
#include <time.h>

namespace bsptest::detail {

using namespace std::literals;
namespace syscall = qos::syscall;

constexpr int BAD_ARGUMENTS = 99;
constexpr std::uint32_t CALLS_PER_TURN = 50;	// then the others on the core
constexpr double BUSY = 15;	// per cent of CPU 0: more than it has to do by itself

std::uint32_t address_of(const auto &object) { return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&object)); }
std::uint32_t address_of(const std::string_view text) { return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(text.data())); }

struct Call {
	std::string_view name;
	bool is_on_boot_processor;
	void (*make)();
};

constexpr auto NAME = "bsptest.none"sv;	// no export and no topic

constexpr Call CALLS[] = {
	{"LOOKUP", true, [] { qos::runtime::system_call(syscall::LOOKUP, address_of(NAME), NAME.size()); }},
	{"GROW_HEAP (0 pages)", true, [] { qos::runtime::system_call(syscall::GROW_HEAP, 0); }},
	{"EVENT_FIND", true, [] { qos::runtime::system_call(syscall::EVENT_FIND, address_of(NAME), NAME.size()); }},
	{"EVENT_RECEIVE", true, [] { events::Event event{}; qos::runtime::system_call(syscall::EVENT_RECEIVE, address_of(event)); }},
	{"STATUS", true, [] { std::uint32_t code = 0; qos::runtime::system_call(syscall::STATUS, 1, address_of(code)); }},
	{"PROGRAM", false, [] { qos::runtime::system_call(syscall::PROGRAM); }},
	{"CLOCK", false, [] { std::int64_t time = 0; qos::runtime::system_call(syscall::CLOCK, syscall::MONOTONIC_CLOCK, address_of(time)); }},
	{"YIELD (0)", false, [] { qos::runtime::system_call(syscall::YIELD, 0); }},
};

std::int64_t now()
{
	timespec time{};
	clock_gettime(CLOCK_MONOTONIC, &time);
	return std::int64_t{time.tv_sec} * 1000000000 + time.tv_nsec;
}

// Whether CPU 0 was as busy as the call says
bool measure(const Call &call, const std::uint32_t seconds)
{
	cpus::Usage before{};
	cpus::Usage after{};
	std::uint32_t made = 0;
	std::int64_t inside = 0;	// nanoseconds in the calls alone
	const auto end = now() + std::int64_t{seconds} * 1000000000;
	if (!cpus::usage(0, before)) {
		return false;
	}
	for (auto start = now(); start < end; start = now()) {
		for (std::uint32_t i = 0; i < CALLS_PER_TURN; ++i) {
			call.make();
		}
		inside += now() - start;
		made += CALLS_PER_TURN;
		qos::runtime::system_call(syscall::YIELD, 0);
	}
	if (!cpus::usage(0, after) || after.tsc <= before.tsc) {
		return false;
	}
	const double busy = 100.0 * (1.0 - static_cast<double>(after.halted_cycles - before.halted_cycles)
		/ static_cast<double>(after.tsc - before.tsc));
	const bool is_as_expected = (busy > BUSY) == call.is_on_boot_processor;
	qos::runtime::println("{:<20} {:<12} {:>8} calls {:>8.2f} us each   CPU 0 {:>5.1f}% busy{}", call.name,
		call.is_on_boot_processor ? "CPU 0"sv : "own core"sv, made, static_cast<double>(inside) / made / 1000, busy,
		is_as_expected ? ""sv : "   NOT AS EXPECTED"sv);
	qos::runtime::stream::out().flush();
	return is_as_expected;
}

} // namespace bsptest::detail

int main()
{
	namespace detail = bsptest::detail;
	const auto arguments = qos::runtime::arguments();
	std::uint32_t seconds = 3;
	if (arguments.size() > 1 || (arguments.size() == 1 && std::from_chars(arguments[0].data(), arguments[0].data() + arguments[0].size(),
		seconds).ec != std::errc{}) || seconds == 0) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: bsptest [SECONDS]");
		return detail::BAD_ARGUMENTS;
	}
	int failed = 0;
	for (const auto &call : detail::CALLS) {
		failed += detail::measure(call, seconds) ? 0 : 1;
	}
	qos::runtime::println("bsptest: {} not as expected", failed);
	return failed;
}
