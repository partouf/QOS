#pragma once
// The interface of QKernel's module cpus (Src/cpp/kernel/cpus_module.cpp,
// kernel side qos/kernel/cpu.h): the processors, for modules that must set
// up every one of them (the module perf: each core has its own counters and
// its own CR4). Plain C++: it needs nothing from QOS. Modules only; a
// module links against Output/libcpus.so.
//
//   void set_up(std::uintptr_t argument) { ... }	// runs once on every core
//   cpus::run_on_all(reinterpret_cast<std::uintptr_t>(&set_up), 0);
#include <cstdint>

namespace cpus {

// cpus::count() -> the processors that run (the boot processor included)
std::uint32_t count();

// cpus::run_on_all(function, argument) -> how many processors ran
// function(argument) (count() if all did). function is the address of a
// `void function(std::uintptr_t argument)` in ring 0 (a module's: exports
// take numbers, so the address as one); it runs on the calling processor
// first, then on every other through an interrupt (IPI), each with
// interrupts off, and the call waits until all have. A processor that
// doesn't within about a second (busy with interrupts off) is left out
// and may run it later: function and argument must stay valid.
std::uint32_t run_on_all(std::uintptr_t function, std::uintptr_t argument);

} // namespace cpus
