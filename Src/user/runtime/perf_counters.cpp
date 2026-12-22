// The performance counters, read by the program (qos/runtime/perf_counters.h)
#include "qos/runtime/perf_counters.h"
#include "qos/runtime/module_call.h"
#include "qos/abi/syscall.h"
#include "qos/modules/perf.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace qos::runtime::perf_counters::detail {

// rdpmc's ECX for Intel's fixed counters (bit 30)
constexpr std::uint32_t INTEL_FIXED_INSTRUCTIONS = 0x40000000;
constexpr std::uint32_t INTEL_FIXED_CYCLES = 0x40000001;
constexpr std::uint32_t INTEL_FIXED_REFERENCE = 0x40000002;
// AMD: the general counters perf set up
constexpr std::uint32_t AMD_CYCLES = 0;
constexpr std::uint32_t AMD_INSTRUCTIONS = 1;

std::uint64_t read_counter(const std::uint32_t counter)
{
	std::uint32_t low, high;
	asm volatile("rdpmc" : "=a"(low), "=d"(high) : "c"(counter));
	return std::uint64_t{high} << 32 | low;
}

std::uint64_t read_tsc()
{
	std::uint32_t low, high;
	asm volatile("rdtsc" : "=a"(low), "=d"(high));
	return std::uint64_t{high} << 32 | low;
}

void fence()
{
	asm volatile("lfence" : : : "memory");
}

} // namespace qos::runtime::perf_counters::detail

namespace qos::runtime {

PerfCounts operator-(const PerfCounts &after, const PerfCounts &before)
{
	return PerfCounts{after.instructions - before.instructions, after.cycles - before.cycles,
		after.reference_cycles - before.reference_cycles};
}

PerfCounters::PerfCounters() : vendor_{perf::Vendor::NONE}
{
	using namespace std::literals;
	// perf::info(std::span<char>), mangled with the span's extent, a size_t
	const auto id = lookup_export(sizeof(std::size_t) == 8 ? "_ZN4perf4infoESt4spanIcLm18446744073709551615EE"sv
		: "_ZN4perf4infoESt4spanIcLj4294967295EE"sv);
	perf::Info info{};
	if (id != syscall::ERROR
		&& call<bool(std::span<char>)>(id, std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)})) {
		vendor_ = info.vendor;
	}
}

bool PerfCounters::available() const
{
	return vendor_ != perf::Vendor::NONE;
}

std::string_view PerfCounters::vendor() const
{
	using namespace std::literals;
	return vendor_ == perf::Vendor::INTEL ? "Intel"sv : vendor_ == perf::Vendor::AMD ? "AMD"sv : "none"sv;
}

PerfCounts PerfCounters::read() const
{
	namespace detail = perf_counters::detail;
	PerfCounts counts{};
	detail::fence();
	if (vendor_ == perf::Vendor::INTEL) {
		counts = PerfCounts{detail::read_counter(detail::INTEL_FIXED_INSTRUCTIONS),
			detail::read_counter(detail::INTEL_FIXED_CYCLES), detail::read_counter(detail::INTEL_FIXED_REFERENCE)};
	} else if (vendor_ == perf::Vendor::AMD) {
		counts = PerfCounts{detail::read_counter(detail::AMD_INSTRUCTIONS), detail::read_counter(detail::AMD_CYCLES),
			detail::read_tsc()};
	}
	detail::fence();
	return counts;
}

} // namespace qos::runtime
