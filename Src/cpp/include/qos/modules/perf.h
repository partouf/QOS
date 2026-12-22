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

// Info::vendor: whose counters these are
enum class Vendor : std::uint32_t {
	NONE = 0,	// no counters it knows: nothing switched on
	INTEL = 1,
	AMD = 2,
};

struct Info {
	Vendor vendor;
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
[[nodiscard]] bool info(std::span<char> out);

[[nodiscard]] inline bool info(Info &info)
{
	return perf::info(std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)});
}

// Counting an event of one's choice, on one's own processor (Docs/Perf.md,
// milestone 4): claim gives a counter of the calling processor that counts
// it, read with rdpmc; release gives it back (also when the program ends).
// A counter that already counts the same event is shared: the counters
// aren't set back to 0, a program takes differences of what it reads.
//
//   const auto counter = perf::claim(0xC2 | perf::COUNT_USER);	// AMD: branches retired, in ring 3
//   if (counter != perf::NO_COUNTER) { ... rdpmc(counter) ... perf::release(cpus::current(), counter); }
//
// The selection is the event select register's value (AMD's PerfEvtSel,
// Intel's IA32_PERFEVTSELx; the event numbers: the vendor's manuals), of
// these fields only: claim switches the counter on itself, never with an
// interrupt
constexpr std::uint64_t EVENT = 0xFF;			// the event's number
constexpr std::uint64_t UNIT_MASK = 0xFF00;		// which of its kinds
constexpr std::uint64_t COUNT_USER = 1u << 16;		// in ring 3
constexpr std::uint64_t COUNT_KERNEL = 1u << 17;	// in rings 0 to 2: one of the two at least
constexpr std::uint64_t EDGE = 1u << 18;
constexpr std::uint64_t INVERT = 1u << 23;
constexpr std::uint64_t COUNTER_MASK = 0xFF000000;
constexpr std::uint64_t AMD_EVENT_HIGH = 0xFull << 32;	// AMD: the event number's bits 8-11
// Intel's fixed counters, given by these selections (rings 0 and 3): 0xC0,
// instructions retired; 0x3C, core cycles; and Linux's pseudo event for
// reference cycles, which only the fixed counter counts
constexpr std::uint64_t INTEL_REFERENCE_CYCLES = 0x0300;

constexpr std::uint32_t NO_COUNTER = 0xFFFFFFFF;

// perf::claim(selection) -> rdpmc's number of a counter on the calling
// processor that counts selection from now on, NO_COUNTER if all are taken
// for other events, a field isn't one of the above or neither ring is
// chosen
std::uint32_t claim(std::uint64_t selection);

// perf::release(cpu, counter) -> whether the calling program had claimed
// counter (rdpmc's number) on processor cpu; it gives one claim back
bool release(std::uint32_t cpu, std::uint32_t counter);

// Counting on every processor, for counting another program: where it will
// run isn't known before it starts (data/bin/perfstat). Each processor
// runs the call itself (cpus::run_on_all): a call costs every core an
// interrupt.
//
//   perf::claim_all(selection);	// before the program starts
//   std::vector<std::uint64_t> before(cpus::count() * selections.size());
//   perf::read_all(selections, before);	// then again when it ended:
//   the difference on the processor it ran on (programs::Info::cpu)
//
// perf::claim_all(selection) -> on how many processors a counter
// counts selection for the calling program from now on (as claim, on each)
std::uint32_t claim_all(std::uint64_t selection);

// perf::read_all(selections, out) -> every processor's counters of
// these selections that count for the calling program (claimed, or set up
// at boot): out[cpu * selections + i], NOT_COUNTED where none does; false
// if out isn't cpus::count() * selections values or a processor didn't
// answer in time. Call the overload below.
constexpr std::uint64_t NOT_COUNTED = 0xFFFFFFFFFFFFFFFF;
[[nodiscard]] bool read_all(std::span<const char> selections, std::span<char> out);

[[nodiscard]] inline bool read_all(const std::span<const std::uint64_t> selections, const std::span<std::uint64_t> out)
{
	return perf::read_all(std::span<const char>{reinterpret_cast<const char *>(selections.data()), selections.size_bytes()},
		std::span<char>{reinterpret_cast<char *>(out.data()), out.size_bytes()});
}

// perf::release_all(selection) -> on how many processors the calling
// program gave one claim of selection back
std::uint32_t release_all(std::uint64_t selection);

} // namespace perf
