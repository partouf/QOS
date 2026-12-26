#pragma once
// The interface of QKernel's module threads (Src/cpp/kernel/modules/threads_module.cpp,
// kernel side qos/kernel/threads.h): threads in programs (Docs/Threads.md).
// Plain C++: it needs nothing from QOS. Open to programs: link against
// Output/libthreads.so (target_link_libraries(NAME PRIVATE threads)).
// Programs start a thread through the runtime, qos::runtime::threads::start
// (qos/runtime/threads.h), which takes C++'s types for what start() below
// takes as numbers:
//
//   void work(void *argument) { ... }	// returning ends the thread with 0; argument: not nullptr
//   const auto stack_top = threads::allocate_stack(65536);	// 0: none
//   const auto block = qos::runtime::thread_storage::make(stack_top);	// its thread-local storage
//   const auto thread = qos::runtime::threads::start(&work, argument, block,
//       {.work = threads::Work::HEAVY, .if_unmet = threads::IfUnmet::WAIT});	// nothing: not started
//   std::uint32_t exit_value;
//   threads::join(*thread, std::span<char>{reinterpret_cast<char *>(&exit_value), sizeof(exit_value)});
//   threads::release_stack(stack_top);	// after the join: the thread has left it
//
// A thread runs in ring 3 like the program's first one (its main thread),
// in the same address space, on the core the kernel picked; the system
// calls and module calls it makes are the program's. Ending:
// - the thread's function returns (exit value 0), it calls threads::exit
//   or the system call EXIT_THREAD: only this thread ends (the main thread,
//   and with it the program, below);
// - the system call EXIT (exit(), _exit()) in any thread ends the program;
// - a CPU exception in a thread ends only that thread (exit value 128 +
//   the signal, as a program's);
// - when the main thread ends (or END ends the program), every other
//   thread is ended (at once in ring 3, through an IPI to its core; on its
//   way out of a call it is in; a join() it waits in gives up), and the
//   program ends once all of them have.
// Until join() collects it, an ended thread keeps its slot (as many as
// the kernel heap holds); the program's end frees what it left.
#include <cstdint>
#include <span>

namespace threads {

constexpr std::uint32_t FAILED = 0xFFFFFFFF;	// start(): no thread started
constexpr std::uint32_t MAIN = 0;	// self() in the program's first thread: no started thread has this id

// What a thread needs, three questions the program answers and the kernel
// turns into a place (Docs/Threads.md, "Placement"). Zero is always the
// least demanding answer.

// How intensive its work is
enum class Work : std::uint32_t {
	LIGHT = 0,	// mostly waits: a shared core is enough
	HEAVY = 1,	// computes: wants a core of its own
};

// How often it refers to memory it shares with the thread that starts it
enum class SharedMemory : std::uint32_t {
	RARELY = 0,	// another core, ideally away from the starting thread's caches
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

// threads::start(entry, argument, stack_top, thread_pointer, work,
// shared_memory, if_unmet) -> the new thread's id, FAILED if none started:
// a thread of the calling program that runs entry(argument) (entry: the
// address of a `void entry(void *)` in the program; argument: not nullptr,
// refused; the kernel only hands it on) on the stack below stack_top (the
// program's writable memory, 16-byte aligned; the kernel writes the first
// 20 bytes below it), with thread_pointer as GS's base from its first
// instruction on (its block of thread-local storage,
// qos/runtime/thread_storage.h: as if it had called SET_THREAD_BASE and
// loaded GS; 0: none, as the system call's 0). work, shared_memory,
// if_unmet: a Work, SharedMemory and IfUnmet as numbers. Also FAILED when
// the table of threads is full or no core has room.
std::uint32_t start(std::uintptr_t entry, void *argument, std::uintptr_t stack_top, std::uintptr_t thread_pointer,
	std::uint32_t work, std::uint32_t shared_memory, std::uint32_t if_unmet);

// threads::allocate_stack(size) -> the top of a new stack for a thread of
// the calling program (16-byte aligned, for start()), 0 if none: size
// bytes (rounded up to pages, 1 to MAX_STACK), in a slot of its own of the
// program's thread stack area, with at least a page below it that is never
// mapped, so an overflow faults (ending the thread) instead of running into
// other memory. At most MAX_STACKS at once. A slot given back keeps its
// pages for the next stack there: the memory goes back when the program
// ends (as the heap's), and a stack may hold what the program's last one
// there left.
constexpr std::uint32_t MAX_STACK = 0x3FF000;	// 4MB less a page
constexpr std::uint32_t MAX_STACKS = 64;
std::uintptr_t allocate_stack(std::uint32_t size);

// Give back the stack whose top allocate_stack() returned, once no thread
// runs on it (after join(), or try_join() of a detached one); false if it
// isn't one of the program's in use
bool release_stack(std::uintptr_t top);

// End the calling thread with exit_value (a returning thread function
// comes here with 0); from the main thread: the program ends
void exit(std::uint32_t exit_value);

// The calling thread's id (as start() returned it), MAIN in the program's
// first thread: a key for what each thread keeps of its own (errno, TLS)
std::uint32_t self();

// A thread of a program, as info() gives it: its id (as start() returned
// it), the core it runs on (or ran on), and whether it has ended
constexpr std::uint32_t THREAD_RUNNING = 0;
constexpr std::uint32_t THREAD_ENDED = 1;
struct ThreadInfo {
	std::uint32_t id;
	std::uint32_t cpu;
	std::uint32_t state;	// THREAD_RUNNING or THREAD_ENDED (not joined yet)
};
static_assert(sizeof(ThreadInfo) == 12);

// threads::info(program, index, out) -> fills a ThreadInfo (out exactly
// sizeof(ThreadInfo) bytes) for the started thread with this index (0, 1,
// ...: in no particular order) of the program with that number
// (programs::Info::number); the main thread isn't among them (its core is
// programs::Info::cpu). False past the last. Only reads, on the caller's
// core. Open to programs, as programs::info. Call the overload below.
[[nodiscard]] bool info(std::uint32_t program, std::uint32_t index, std::span<char> out);
[[nodiscard]] inline bool info(const std::uint32_t program, const std::uint32_t index, ThreadInfo &thread)
{
	return threads::info(program, index, std::span<char>{reinterpret_cast<char *>(&thread), sizeof(thread)});
}

// What wait_while() came back for
enum class WaitResult : std::uint32_t {
	WOKEN = 0,	// wake_waiting() (or the program's end: it is ended on its way out)
	CHANGED = 1,	// the word didn't hold expected: no wait
	TIMED_OUT = 2,
	FAILED = 3,	// address not the program's, not 4-byte aligned, or too many waiting
};

// threads::wait_while(address, expected, timeout_microseconds) -> a
// WaitResult as a number: wait while the 32-bit word at address (the
// calling program's memory) holds expected, until wake_waiting() for that
// address, or timeout_microseconds (0: no limit). The word is compared once,
// as the wait begins, under the same lock as wake_waiting(): a change and
// its wake made after the caller read expected are never missed. Waking up
// says nothing about the word: look at it again (Linux's futex wait; the
// locks of libposix and the runtime are built on it).
std::uint32_t wait_while(std::uintptr_t address, std::uint32_t expected, std::uint32_t timeout_microseconds);

// Wake at most count of the calling program's flows that wait_while() on
// address (0xFFFFFFFF: all); how many were woken
std::uint32_t wake_waiting(std::uintptr_t address, std::uint32_t count);

// Being woken by a module (modules only): a module that makes the calling
// flow wait for something it notices itself (netstack: a socket's data)
// names the flow by programs::current() and self(), and does
//   if (!threads::prepare_wake()) { ...rest instead (the kernel's own work, the program ending, no room) }
//   record (program, thread) where the noticing side finds it
//   look once more: if it's there, cancel_wake(); else wait_for_wake(timeout)
//   take the record back
// while the noticing side, on any core (also in the boot processor's
// background work), calls wake(program, thread). A wake() after
// prepare_wake() counts, also one before wait_for_wake(); one for a flow
// that doesn't wait (any more) does nothing (numbers and thread ids are
// never reused). The program's end wakes it too. The flow waits without
// using its core (a shared core runs the others).
// wait_for_wake(timeout_microseconds, 0: no limit) -> a WaitResult as a
// number (WOKEN, TIMED_OUT, FAILED: no prepare_wake()); it ends the wait
// either way.
bool prepare_wake();
std::uint32_t wait_for_wake(std::uint32_t timeout_microseconds);
void cancel_wake();
bool wake(std::uint32_t program, std::uint32_t thread);

// Wait until thread (one of the calling program's) has ended, its exit
// value into exit_value (4 bytes), and free its slot; false if there is no
// such thread (or joined already), it is the calling thread, another join()
// waits for it, exit_value isn't 4 bytes, or the program is asked to end
// meanwhile. The caller waits without using its core: a shared core runs
// its other tasks meanwhile.
bool join(std::uint32_t thread, std::span<char> exit_value);

// join() without waiting: false also when the thread hasn't ended yet
bool try_join(std::uint32_t thread, std::span<char> exit_value);

} // namespace threads
