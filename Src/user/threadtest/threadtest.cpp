// threadtest: threads in a program (qos/modules/threads.h, Docs/Threads.md).
// Each check prints a line; the last one says how many failed, and the
// exit code is 0 if none did. Before it exits it leaves two threads
// running, one yielding forever on a shared core and one spinning in ring 3
// on a core of its own without a call: the program's end must end both
// (QKernel prints "data/test/threadtest exited" only once it has).
#include "qos/modules/threads.h"
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"
#include "qos/runtime/threads.h"
#include "qos/abi/syscall.h"

#include <atomic>
#include <cstdint>
#include <span>
#include <string_view>

namespace threadtest::detail {

// What a thread gets that has no use for its argument: threads::start
// refuses 0
constexpr std::uintptr_t NO_ARGUMENT = 1;
constexpr std::uint32_t COUNT = 1000000;
constexpr std::uint32_t STACK_BYTES = 16384;
constexpr std::uint32_t STACKS = 8;
constexpr std::uint32_t NO_ROOM = 1000;	// starts_and_joins: its core had no room for another task

alignas(16) char stacks[STACKS][STACK_BYTES];
std::uint32_t next_stack;
std::atomic<std::uint32_t> counter;
std::uint32_t checks;
std::uint32_t failed;

std::uintptr_t stack_top()
{
	return reinterpret_cast<std::uintptr_t>(stacks[next_stack++ % STACKS] + STACK_BYTES);
}

void check(const std::string_view what, const bool ok)
{
	++checks;
	failed += ok ? 0 : 1;
	qos::runtime::println("threadtest: {} {}", what, ok ? "ok" : "FAILED");
	qos::runtime::stream::out().flush();
}

std::uint32_t start(void (*entry)(std::uintptr_t), const std::uintptr_t argument, const threads::Work work,
	const threads::SharedMemory shared_memory, const threads::IfUnmet if_unmet, const std::uintptr_t top = stack_top())
{
	return threads::start(reinterpret_cast<std::uintptr_t>(entry), reinterpret_cast<void *>(argument), top, 0,
		static_cast<std::uint32_t>(work), static_cast<std::uint32_t>(shared_memory), static_cast<std::uint32_t>(if_unmet));
}

// The thread's exit value, or FAILED if join() says no
std::uint32_t join(const std::uint32_t thread)
{
	std::uint32_t value = 0;
	return threads::join(thread, std::span<char>{reinterpret_cast<char *>(&value), sizeof(value)}) ? value
		: threads::FAILED;
}

void yield()
{
	std::uint32_t number = qos::syscall::YIELD;
	asm volatile("int 0x80" : "+a"(number) : "b"(0) : "memory", "cc");
}

void count(std::uintptr_t)
{
	for (std::uint32_t i = 0; i < COUNT; ++i) {
		counter.fetch_add(1, std::memory_order_relaxed);
	}
}

void exit_with(const std::uintptr_t value)
{
	threads::exit(static_cast<std::uint32_t>(value));
}

// A value in st(0) across YIELDs, which switch tasks on a shared core
void keeps_x87(std::uintptr_t)
{
	std::uint32_t wrong = 0;
	for (std::uint32_t turn = 1; turn <= 20; ++turn) {
		const double value = turn + 0.25;
		double back = 0;
		std::uint32_t number = qos::syscall::YIELD;
		asm volatile("fld qword ptr %2\n\t"
			"int 0x80\n\t"
			"fstp qword ptr %0"
			: "=m"(back), "+a"(number)
			: "m"(value), "b"(0)
			: "memory", "cc");
		wrong += back == value ? 0 : 1;
	}
	threads::exit(wrong);
}

void exits_by_system_call(void *)
{
	qos::runtime::threads::exit_thread(43);
}

void exit_with_self(std::uintptr_t)
{
	threads::exit(threads::self());
}

void joins_itself(std::uintptr_t)
{
	threads::exit(join(threads::self()) == threads::FAILED ? 0 : 1);
}

void yields_then_exits(const std::uintptr_t value)
{
	for (std::uint32_t i = 0; i < 5; ++i) {
		yield();
	}
	threads::exit(static_cast<std::uint32_t>(value));
}

// On a shared core, start another thread there and join it: this task
// blocks while the other runs on the same core
void starts_and_joins(std::uintptr_t)
{
	const auto inner = threads::start(reinterpret_cast<std::uintptr_t>(&yields_then_exits), reinterpret_cast<void *>(5),
		stack_top(), 0, static_cast<std::uint32_t>(threads::Work::LIGHT), static_cast<std::uint32_t>(threads::SharedMemory::OFTEN),
		static_cast<std::uint32_t>(threads::IfUnmet::FAIL));
	threads::exit(inner == threads::FAILED ? NO_ROOM : join(inner));
}

void spins_forever(std::uintptr_t)
{
	for (volatile std::uint32_t i = 0;; i = i + 1) {
	}
}

void faults(std::uintptr_t)
{
	*reinterpret_cast<volatile std::uint32_t *>(std::uintptr_t{0}) = 1;
}

// Fills 48KB of its stack: fits a 64KB stack
void fills_stack(std::uintptr_t)
{
	volatile char buffer[48 * 1024];
	for (std::uint32_t i = 0; i < sizeof(buffer); i += 512) {
		buffer[i] = static_cast<char>(i / 512);
	}
	threads::exit(buffer[512] == 1 && buffer[47 * 1024] == 94 ? 0 : 1);
}

// Recurses without end: runs off its stack into the page below
std::uint32_t recurse(const std::uint32_t depth)
{
	volatile char frame[256];
	frame[0] = static_cast<char>(depth);
	if (depth == 0xFFFFFFFF) {	// never: 4MB of stack end long before
		return 0;
	}
	return recurse(depth + 1) + frame[0];
}

void overflows(std::uintptr_t)
{
	threads::exit(recurse(0));
}

void yields_forever(std::uintptr_t)
{
	for (;;) {
		yield();
	}
}

} // namespace threadtest::detail

int main()
{
	namespace t = threadtest::detail;

	// computing threads on cores of their own, counting with the main thread
	const auto first = t::start(t::count, t::NO_ARGUMENT, threads::Work::HEAVY, threads::SharedMemory::RARELY, threads::IfUnmet::START_ANYWAY);
	const auto second = t::start(t::count, t::NO_ARGUMENT, threads::Work::HEAVY, threads::SharedMemory::OFTEN, threads::IfUnmet::START_ANYWAY);
	t::check("two HEAVY threads start", first != threads::FAILED && second != threads::FAILED && first != second);
	t::count(0);
	const auto first_value = t::join(first);
	const auto second_value = t::join(second);
	t::check("they return 0", first_value == 0 && second_value == 0);
	qos::runtime::println("threadtest: counter {} (of {})", t::counter.load(), 3 * t::COUNT);
	t::check("the counter adds up", t::counter.load() == 3 * t::COUNT);
	t::check("a joined thread can't be joined again", t::join(first) == threads::FAILED);

	// mostly waiting: a task on a shared core
	const auto light = t::start(t::exit_with, 42, threads::Work::LIGHT, threads::SharedMemory::RARELY, threads::IfUnmet::FAIL);
	const auto by_call = qos::runtime::threads::start(&t::exits_by_system_call, &t::counter, t::stack_top(), 0,
		{.work = threads::Work::LIGHT});
	t::check("EXIT_THREAD ends only the thread, with 43", by_call && t::join(*by_call) == 43);
	t::check("LIGHT thread exits with 42", light != threads::FAILED && t::join(light) == 42);
	const auto x87 = t::start(t::keeps_x87, t::NO_ARGUMENT, threads::Work::LIGHT, threads::SharedMemory::RARELY, threads::IfUnmet::START_ANYWAY);
	t::check("x87 state kept across switches", x87 != threads::FAILED && t::join(x87) == 0);

	// self(): the main thread, and threads on both kinds of core (the shared
	// core's switches must keep it)
	t::check("self() in the main thread is MAIN", threads::self() == threads::MAIN);
	const auto shared_self = t::start(t::exit_with_self, t::NO_ARGUMENT, threads::Work::LIGHT, threads::SharedMemory::RARELY,
		threads::IfUnmet::START_ANYWAY);
	const auto own_self = t::start(t::exit_with_self, t::NO_ARGUMENT, threads::Work::HEAVY, threads::SharedMemory::RARELY,
		threads::IfUnmet::START_ANYWAY);
	t::check("self() of a LIGHT thread is its id", shared_self != threads::FAILED && t::join(shared_self) == shared_self);
	t::check("self() of a HEAVY thread is its id", own_self != threads::FAILED && t::join(own_self) == own_self);

	// join() waits without its core
	t::check("joining itself refused", t::join(t::start(t::joins_itself, t::NO_ARGUMENT, threads::Work::LIGHT,
		threads::SharedMemory::RARELY, threads::IfUnmet::START_ANYWAY)) == 0);
	t::check("MAIN can't be joined", t::join(threads::MAIN) == threads::FAILED);
	const auto nested = t::start(t::starts_and_joins, t::NO_ARGUMENT, threads::Work::LIGHT, threads::SharedMemory::RARELY,
		threads::IfUnmet::FAIL);
	const auto nested_value = nested != threads::FAILED ? t::join(nested) : threads::FAILED;
	if (nested_value == t::NO_ROOM) {	// run from sh, the shared core may have no room for another task
		qos::runtime::println("threadtest: a thread on a shared core joins one beside it: no room for it there");
	} else {
		t::check("a thread on a shared core joins one beside it", nested_value == 5);
	}

	// a fault ends only the thread: 128 + SIGSEGV
	const auto faulting = t::start(t::faults, t::NO_ARGUMENT, threads::Work::LIGHT, threads::SharedMemory::RARELY, threads::IfUnmet::START_ANYWAY);
	t::check("a fault ends the thread with 139", faulting != threads::FAILED && t::join(faulting) == 139);

	// stacks from the kernel: an unmapped page below each one
	t::check("a stack of 0 bytes refused", threads::allocate_stack(0) == 0);
	t::check("a stack over MAX_STACK refused", threads::allocate_stack(threads::MAX_STACK + 1) == 0);
	const auto roomy = threads::allocate_stack(65536);
	t::check("a 64KB stack", roomy != 0 && roomy % 16 == 0);
	const auto filling = t::start(t::fills_stack, t::NO_ARGUMENT, threads::Work::LIGHT, threads::SharedMemory::RARELY,
		threads::IfUnmet::START_ANYWAY, roomy);
	t::check("48KB used of it", filling != threads::FAILED && t::join(filling) == 0);
	const auto small = threads::allocate_stack(16384);
	const auto overflowing = t::start(t::overflows, t::NO_ARGUMENT, threads::Work::LIGHT, threads::SharedMemory::RARELY,
		threads::IfUnmet::START_ANYWAY, small);
	t::check("an overflow faults: 139", small != 0 && overflowing != threads::FAILED && t::join(overflowing) == 139);
	t::check("a stack given back", threads::release_stack(small));
	t::check("not twice", !threads::release_stack(small));
	t::check("not one that isn't a stack's top", !threads::release_stack(roomy - 16));
	const auto again = threads::allocate_stack(4096);
	t::check("another in its place", again != 0 && again != roomy);	// a free slot at random
	std::uint32_t allocated = 2;
	std::uintptr_t tops[threads::MAX_STACKS] = {roomy, again};
	while (allocated < threads::MAX_STACKS) {
		tops[allocated] = threads::allocate_stack(4096);
		if (tops[allocated] == 0) {
			break;
		}
		++allocated;
	}
	t::check("MAX_STACKS of them, no more", allocated == threads::MAX_STACKS && threads::allocate_stack(4096) == 0);
	std::uint32_t released = 0;
	for (std::uint32_t i = 0; i < allocated; ++i) {
		released += threads::release_stack(tops[i]) ? 1 : 0;
	}
	t::check("all given back", released == threads::MAX_STACKS);

	// refused
	t::check("unaligned stack refused", t::start(t::count, t::NO_ARGUMENT, threads::Work::LIGHT, threads::SharedMemory::RARELY, threads::IfUnmet::START_ANYWAY,
		t::stack_top() - 4) == threads::FAILED);
	t::check("stack outside the program refused", t::start(t::count, t::NO_ARGUMENT, threads::Work::LIGHT, threads::SharedMemory::RARELY,
		threads::IfUnmet::START_ANYWAY, 0xC0000000) == threads::FAILED);
	t::check("bad Work refused", threads::start(reinterpret_cast<std::uintptr_t>(&t::count),
		reinterpret_cast<void *>(t::NO_ARGUMENT), t::stack_top(), 0, 7, 0, 0) == threads::FAILED);
	t::check("a nullptr argument refused", t::start(t::count, 0, threads::Work::LIGHT, threads::SharedMemory::RARELY,
		threads::IfUnmet::START_ANYWAY) == threads::FAILED);

	// placement that may not be met here: report only
	const auto near = t::start(t::exit_with, 7, threads::Work::HEAVY, threads::SharedMemory::OFTEN, threads::IfUnmet::FAIL);
	qos::runtime::println("threadtest: HEAVY OFTEN FAIL: {}", near == threads::FAILED ? "not met" : "started");
	if (near != threads::FAILED) {
		t::check("it exits with 7", t::join(near) == 7);
	}

	const auto forever = t::start(t::yields_forever, t::NO_ARGUMENT, threads::Work::LIGHT, threads::SharedMemory::RARELY, threads::IfUnmet::START_ANYWAY);
	t::check("a thread left running", forever != threads::FAILED);
	const auto spinning = t::start(t::spins_forever, t::NO_ARGUMENT, threads::Work::HEAVY, threads::SharedMemory::RARELY,
		threads::IfUnmet::FAIL);
	t::check("a thread left spinning in ring 3", spinning != threads::FAILED);
	qos::runtime::println("threadtest: {} checks, {} failed", t::checks, t::failed);
	return t::failed == 0 ? 0 : 1;
}
