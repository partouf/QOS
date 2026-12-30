#pragma once
// The interface of QKernel's module cpus (Src/cpp/kernel/modules/cpus_module.cpp,
// kernel side qos/kernel/cpu.h): the processors, for modules that must set
// up every one of them (the module perf: each core has its own counters and
// its own CR4), and which processors are shared by programs
// (Docs/Cooperative.md). Plain C++: it needs nothing from QOS. count(),
// is_shared(), usage() and topology() are open to programs too, the rest is for
// modules only;
// link against Output/libcpus.so (a program: target_link_libraries(NAME
// PRIVATE cpus)).
//
//   void set_up(std::uintptr_t argument) { ... }	// runs once on every core
//   cpus::run_on_all(reinterpret_cast<std::uintptr_t>(&set_up), 0);
#include <cstdint>
#include <span>

namespace cpus {

// cpus::count() -> the processors that run (the boot processor included);
// they are numbered 0 (the boot processor) .. count() - 1
std::uint32_t count();

// cpus::current() -> the number of the processor the call runs on: the
// caller's (a module's export runs on its caller's processor)
std::uint32_t current();

// cpus::is_shared(cpu) -> whether processor number cpu is shared by
// programs that allow sharing (cpus::share); false for one that isn't, the
// boot processor (it runs no programs) and a number past count() - 1
[[nodiscard]] bool is_shared(std::uint32_t cpu);

// How busy a processor has been: cpus::usage(cpu, out) fills a Usage (out
// exactly sizeof(Usage) bytes); false past count() - 1. Two readings
// apart: busy = 1 - (halted difference) / (tsc difference). Open to
// programs. Call the overload below.
struct Usage {
	std::uint64_t halted_cycles;	// TSC cycles it spent halted (idle) since it started
	std::uint64_t tsc;		// the TSC when it was read (the same on every core)
};
static_assert(sizeof(Usage) == 16);
[[nodiscard]] bool usage(std::uint32_t cpu, std::span<char> out);

[[nodiscard]] inline bool usage(const std::uint32_t cpu, Usage &usage)
{
	return cpus::usage(cpu, std::span<char>{reinterpret_cast<char *>(&usage), sizeof(usage)});
}

// Where a processor sits in the machine (Docs/Threads.md, "What processors share"), read
// from its own CPUID as it started: cpus::topology(cpu, out) fills a
// Topology (out exactly sizeof(Topology) bytes); false past count() - 1.
// Processors with the same core are SMT siblings (Hyper-Threading: they
// share one core's execution units and its L1 and L2); the same l2 or l3:
// they share that cache; the same package: one chip. The IDs are only for
// comparing: they needn't count from 0 or be consecutive. Open to programs.
// Call the overload below.
constexpr std::uint32_t TOPOLOGY_NONE = 0xFFFFFFFF;	// l2/l3: none, or not known (cache_known says which)

enum class CoreType : std::uint8_t {
	ONE_KIND,	// not a hybrid processor: every core alike
	PERFORMANCE,	// a P-core
	EFFICIENCY,	// an E-core
	OTHER,		// hybrid, of a type QOS doesn't know
};

enum class TopologySource : std::uint8_t {
	NONE,		// nothing known (no CPUID)
	LEAF_1F,	// CPUID leaf 0x1F
	LEAF_0B,	// CPUID leaf 0x0B
	INTEL_LEGACY,	// CPUID leaves 1 and 4
	AMD_LEGACY,	// CPUID leaves 0x80000008 and 0x8000001E
};

struct Topology {
	std::uint32_t apic_id;		// its APIC ID, as its CPUID gives it
	std::uint32_t package;
	std::uint32_t core;
	std::uint32_t thread;		// its number within its core: 0, 1, ...
	std::uint32_t l2;		// TOPOLOGY_NONE: no L2, or sharing not known
	std::uint32_t l3;
	CoreType core_type;
	TopologySource source;
	std::uint8_t l2_known;		// 1: l2 is an ID or (TOPOLOGY_NONE) there is none; 0: not known
	std::uint8_t l3_known;
};
static_assert(sizeof(Topology) == 28);
[[nodiscard]] bool topology(std::uint32_t cpu, std::span<char> out);

[[nodiscard]] inline bool topology(const std::uint32_t cpu, Topology &topology)
{
	return cpus::topology(cpu, std::span<char>{reinterpret_cast<char *>(&topology), sizeof(topology)});
}

// cpus::run_on_all(function, argument) -> how many processors ran
// function(argument) (count() if all did). function is the address of a
// `void function(std::uintptr_t argument)` in ring 0 (a module's: exports
// take numbers, so the address as one); it runs on the calling processor
// first, then on every other through an interrupt (IPI), each with
// interrupts off, and the call waits until all have. A processor that
// doesn't within about a second (busy with interrupts off) is left out
// and may run it later: function and argument must stay valid.
std::uint32_t run_on_all(std::uintptr_t function, std::uintptr_t argument);

// cpus::share(cpu) -> whether processor number cpu (an AP: 1 .. count() - 1)
// is now shared by programs that allow sharing (Docs/Cooperative.md; they
// are started with programs::Redirect::sharing ALLOWED or ONLY) and prints a line
// saying so; a program that doesn't allow it never runs there. At any time,
// for one that no program has to itself; one that is_leaving() stays
// shared. False for the boot processor, one that doesn't run or is busy,
// or one shared already. Clearance 3 or lower (sbin/cores).
[[nodiscard]] bool share(std::uint32_t cpu);

// cpus::unshare(cpu) -> whether shared processor number cpu gets no new
// programs or threads from now on, and takes one of its own again as soon as
// the last there has ended (is_shared() then says false). False if it isn't
// shared or is the last one that takes programs. Clearance 3 or lower.
[[nodiscard]] bool unshare(std::uint32_t cpu);

// cpus::is_leaving(cpu) -> whether processor number cpu is still shared,
// but only until its last program ends (unshare)
[[nodiscard]] bool is_leaving(std::uint32_t cpu);

} // namespace cpus
