#include "timing.h"

#include "qos/modules/programs.h"
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

#include "qos/runtime/clock.h"
#include "qos/runtime/program.h"

namespace sh::timing::detail {

// A moment by the clock and by the TSC, which CPU time is counted in: two of
// them give the TSC's rate
struct Moment {
	std::int64_t nanoseconds;
	std::uint64_t cycles;
};

bool is_started = false;
bool has_programs = false;
Moment began;
std::uint64_t own_before;	// the shell's CPU time then
std::uint64_t counted;		// the programs'

Moment now()
{
	const auto time = qos::runtime::clock::monotonic();
	return {time ? time->count() : 0, __builtin_ia32_rdtsc()};
}

// A program's CPU time so far, 0 if QKernel no longer knows it
std::uint64_t cycles_of(const std::uint32_t program)
{
	::programs::Info info;
	const auto places = ::programs::places();
	for (std::uint32_t place = 0; place < places; ++place) {
		if (::programs::info(place, info) && info.number == program) {
			return info.cycles;
		}
	}
	return 0;
}

} // namespace sh::timing::detail

namespace sh::timing {

void start()
{
	detail::is_started = true;
	detail::has_programs = false;
	detail::counted = 0;
	detail::own_before = detail::cycles_of(qos::runtime::program_number());
	detail::began = detail::now();
}

bool is_timing()
{
	return detail::is_started;
}

void count(const std::uint32_t program)
{
	if (detail::is_started) {
		detail::has_programs = true;
		detail::counted += detail::cycles_of(program);
	}
}

void report()
{
	constexpr double NANOSECONDS_PER_SECOND = 1e9;
	const auto ended = detail::now();
	const auto cycles = detail::has_programs ? detail::counted
		: detail::cycles_of(qos::runtime::program_number()) - detail::own_before;
	const auto real = static_cast<double>(ended.nanoseconds - detail::began.nanoseconds) / NANOSECONDS_PER_SECOND;
	const auto cpu = real * static_cast<double>(cycles) / static_cast<double>(ended.cycles - detail::began.cycles);
	detail::is_started = false;
	qos::runtime::stream::out().flush();
	qos::runtime::println(qos::runtime::stream::err(), "real  {:.3f} s", real);
	qos::runtime::println(qos::runtime::stream::err(), "cpu   {:.3f} s", cpu);
}

} // namespace sh::timing
