#pragma once
// The interface of QKernel's module cpus (Src/cpp/kernel/cpus_module.cpp,
// kernel side qos/kernel/cpu.h): the processors, for modules that must set
// up every one of them (the module perf: each core has its own counters and
// its own CR4), and which processors are shared by programs
// (Docs/Cooperative.md). Plain C++: it needs nothing from QOS. count(),
// is_shared() and usage() are open to programs too, the rest is for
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

// cpus::is_shared(cpu) -> whether processor number cpu is shared by
// programs that allow sharing (cpus::share); false for one that isn't, the
// boot processor (it runs no programs) and a number past count() - 1
[[nodiscard]] bool is_shared(std::uint32_t cpu);

// How busy a processor has been: cpus::usage(cpu, out) fills a Usage (out
// exactly sizeof(Usage) bytes); false past count() - 1. Two readings
// apart: busy = 1 - (halted difference) / (tsc difference). Open to
// programs (test/tasklist). Call the overload below.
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
// saying so; a program that doesn't allow it never runs there. For the
// module startup, before it starts programs. False for the boot processor
// or a processor that doesn't run.
[[nodiscard]] bool share(std::uint32_t cpu);

} // namespace cpus
