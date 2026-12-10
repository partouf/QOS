#pragma once
// The interface of QKernel's module threads (Src/cpp/kernel/threads_module.cpp,
// kernel side qos/kernel/threads.h): threads in programs (Docs/Threads.md).
// Plain C++: it needs nothing from QOS. Open to programs: link against
// Output/libthreads.so (target_link_libraries(NAME PRIVATE threads)).
// A module call runs on the caller's core, where its threads belong.
//
// Only the entry point so far: start() starts nothing yet.
//
//   void work(std::uintptr_t argument) { ... }
//   const auto thread = threads::start(reinterpret_cast<std::uintptr_t>(&work), 0, stack_top,
//       static_cast<std::uint32_t>(threads::Work::HEAVY),
//       static_cast<std::uint32_t>(threads::SharedMemory::RARELY),
//       static_cast<std::uint32_t>(threads::IfUnmet::WAIT));
#include <cstdint>

namespace threads {

constexpr std::uint32_t FAILED = 0xFFFFFFFF;	// start(): no thread started

// What a thread needs, three questions the program answers and the kernel
// turns into a place (Docs/Threads.md, "Decided: placement"). Zero is always the
// least demanding answer.

// How intensive its work is
enum class Work : std::uint32_t {
	LIGHT = 0,	// mostly waits: a shared core is enough
	HEAVY = 1,	// computes: wants a core of its own
};

// How often it refers to memory it shares with the main thread
enum class SharedMemory : std::uint32_t {
	RARELY = 0,	// another core, ideally away from the main thread's caches
	OFTEN = 1,	// near it: an SMT sibling, else a core in the same L2/L3 group
};

// What start() does when the first two can't be met now
enum class IfUnmet : std::uint32_t {
	START_ANYWAY = 0,	// start now, wherever there's room
	WAIT = 1,	// wait until they can be met (forever, if the core it
			// waits for is held by a thread that waits for this one)
	FAIL = 2,	// return FAILED
};

// threads::start(entry, argument, stack_top, work, shared_memory, if_unmet)
// -> the new thread's id, FAILED if none started: a thread of the calling
// program that runs entry(argument) (entry: the address of a
// `void entry(std::uintptr_t)` in the program) on the stack below stack_top
// (the program's memory, 16-byte aligned). work, shared_memory, if_unmet:
// a Work, SharedMemory and IfUnmet as numbers (exports take no enums).
// Not built yet: always FAILED.
std::uint32_t start(std::uintptr_t entry, std::uintptr_t argument, std::uintptr_t stack_top,
	std::uint32_t work, std::uint32_t shared_memory, std::uint32_t if_unmet);

} // namespace threads
