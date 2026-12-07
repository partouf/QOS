#pragma once
// The interface of the module perf (Src/modules/perf/perf_module.cpp,
// Docs/Perf.md): the processors' performance counters, switched on on
// every core at boot. Plain C++: it needs nothing from QOS. Open to
// programs (link against Output/libperf.so) and modules.
//
// Intel (CPUID leaf 0xA, version 2 or later, 3 fixed counters): the fixed
// counters count instructions retired, core cycles and reference cycles,
// in rings 0 and 3. AMD (family 10h and later): general counter 0 counts
// processor cycles not halted, counter 1 instructions retired, in rings 0
// and 3. Either way CR4.PCE is set, so programs may read them with rdpmc.
#include <cstdint>
#include <span>

namespace perf {

// Info::vendor
constexpr std::uint32_t NONE = 0;	// no counters it knows: nothing switched on
constexpr std::uint32_t INTEL = 1;
constexpr std::uint32_t AMD = 2;

struct Info {
	std::uint32_t vendor;		// NONE, INTEL, AMD
	std::uint32_t version;		// Intel: CPUID 0xA's version; AMD: the family
	std::uint32_t general_count;	// general counters
	std::uint32_t general_bits;
	std::uint32_t fixed_count;	// fixed counters (AMD: 0)
	std::uint32_t fixed_bits;
	std::uint32_t cores;		// cores they were switched on on
};
static_assert(sizeof(Info) == 28);

// perf::info(out) -> fills an Info (out exactly sizeof(Info) bytes); false
// if out has another size. Call the overload below.
bool info(std::span<char> out);

inline bool info(Info &info)
{
	return perf::info(std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)});
}

} // namespace perf
