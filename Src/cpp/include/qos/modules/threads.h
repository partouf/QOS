#pragma once
// The interface of QKernel's module threads (Src/cpp/kernel/threads_module.cpp,
// kernel side qos/kernel/threads.h): threads in programs (Docs/Threads.md).
// Plain C++: it needs nothing from QOS. Open to programs: link against
// Output/libthreads.so (target_link_libraries(NAME PRIVATE threads)).
//
//   void work(std::uintptr_t argument) { ... }	// returning ends the thread with 0
//   alignas(16) char stack[16384];
//   const auto thread = threads::start(reinterpret_cast<std::uintptr_t>(&work), 0,
//       reinterpret_cast<std::uintptr_t>(stack + sizeof(stack)),
//       static_cast<std::uint32_t>(threads::Work::HEAVY),
//       static_cast<std::uint32_t>(threads::SharedMemory::RARELY),
//       static_cast<std::uint32_t>(threads::IfUnmet::WAIT));
//   std::uint32_t exit_value;
//   threads::join(thread, std::span<char>{reinterpret_cast<char *>(&exit_value), sizeof(exit_value)});
//
// A thread runs in ring 3 like the program's first one (its main thread),
// in the same address space, on the core the kernel picked; the system
// calls and module calls it makes are the program's. Ending:
// - the thread's function returns (exit value 0), it calls threads::exit,
//   or the system call EXIT: only this thread ends (EXIT from the main
//   thread ends the main thread, and with it the program, below);
// - a CPU exception in a thread ends only that thread (exit value 128 +
//   the signal, as a program's);
// - when the main thread ends (or END ends the program), every other
//   thread is asked to end, at its next system call or module call, and
//   the program ends once all of them have: a thread that never makes a
//   call holds the program up.
// Until join() collects it, an ended thread keeps its slot (MAX_THREADS in
// all, every program's together); the program's end frees what it left.
#include <cstdint>
#include <span>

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
			// waits for is held by a thread that waits for this one;
			// it gives up with FAILED when the program is asked to end)
	FAIL = 2,	// return FAILED
};

// threads::start(entry, argument, stack_top, work, shared_memory, if_unmet)
// -> the new thread's id, FAILED if none started: a thread of the calling
// program that runs entry(argument) (entry: the address of a
// `void entry(std::uintptr_t)` in the program) on the stack below stack_top
// (the program's writable memory, 16-byte aligned; the kernel writes the
// first 20 bytes below it). work, shared_memory, if_unmet: a Work,
// SharedMemory and IfUnmet as numbers (exports take no enums). Also FAILED
// when the table of threads is full or no core has room.
std::uint32_t start(std::uintptr_t entry, std::uintptr_t argument, std::uintptr_t stack_top,
	std::uint32_t work, std::uint32_t shared_memory, std::uint32_t if_unmet);

// End the calling thread with exit_value (a returning thread function
// comes here with 0); from the main thread: as the system call EXIT
void exit(std::uint32_t exit_value);

// Wait until thread (one of the calling program's) has ended, its exit
// value into exit_value (4 bytes), and free its slot; false if there is no
// such thread (or joined already), exit_value isn't 4 bytes, or the program
// is asked to end meanwhile
bool join(std::uint32_t thread, std::span<char> exit_value);

} // namespace threads
