// Where a new thread goes (placement.cpp; Docs/Threads.md, "Decided:
// placement")
#pragma once

#include "qos/kernel/cpu.h"
#include "qos/kernel/threads.h"

#include <cstdint>

namespace qos::threads::detail {

// What the program asked for, and where it was asked (the boot processor
// places it)
struct Placement {
	Request request;
	std::uint32_t caller_cpu;
};

// Where a thread goes: a shared core (as a task) or one claimed for it alone
struct Place {
	cpu::Cpu *core;
	bool is_shared;
};

// Where the thread can go as asked; core nullptr if that isn't free now
Place place_as_asked(const Request &request, cpu::Cpu &caller);

// Anywhere there's room: a core of its own first if it computes, a shared
// core first if it mostly waits
Place place_anywhere(const Request &request);

} // namespace qos::threads::detail
