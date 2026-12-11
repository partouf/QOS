// threadtest: threads in a program (qos/modules/threads.h, Docs/Threads.md).
// Each check prints a line; the last one says how many failed, and the
// exit code is 0 if none did. Before it exits it leaves a thread running
// that yields forever: the program's end must end it (QKernel prints
// "data/test/threadtest exited" only once it has).
#include "qos/modules/threads.h"
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"
#include "qos/abi/syscall.h"

#include <atomic>
#include <cstdint>
#include <span>
#include <string_view>

namespace threadtest::detail {

constexpr std::uint32_t COUNT = 1000000;
constexpr std::uint32_t STACK_BYTES = 16384;
constexpr std::uint32_t STACKS = 8;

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
	return threads::start(reinterpret_cast<std::uintptr_t>(entry), argument, top, static_cast<std::uint32_t>(work),
		static_cast<std::uint32_t>(shared_memory), static_cast<std::uint32_t>(if_unmet));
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

void faults(std::uintptr_t)
{
	*reinterpret_cast<volatile std::uint32_t *>(std::uintptr_t{0}) = 1;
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
	const auto first = t::start(t::count, 0, threads::Work::HEAVY, threads::SharedMemory::RARELY, threads::IfUnmet::START_ANYWAY);
	const auto second = t::start(t::count, 0, threads::Work::HEAVY, threads::SharedMemory::OFTEN, threads::IfUnmet::START_ANYWAY);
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
	t::check("LIGHT thread exits with 42", light != threads::FAILED && t::join(light) == 42);
	const auto x87 = t::start(t::keeps_x87, 0, threads::Work::LIGHT, threads::SharedMemory::RARELY, threads::IfUnmet::START_ANYWAY);
	t::check("x87 state kept across switches", x87 != threads::FAILED && t::join(x87) == 0);

	// a fault ends only the thread: 128 + SIGSEGV
	const auto faulting = t::start(t::faults, 0, threads::Work::LIGHT, threads::SharedMemory::RARELY, threads::IfUnmet::START_ANYWAY);
	t::check("a fault ends the thread with 139", faulting != threads::FAILED && t::join(faulting) == 139);

	// refused
	t::check("unaligned stack refused", t::start(t::count, 0, threads::Work::LIGHT, threads::SharedMemory::RARELY, threads::IfUnmet::START_ANYWAY,
		t::stack_top() - 4) == threads::FAILED);
	t::check("stack outside the program refused", t::start(t::count, 0, threads::Work::LIGHT, threads::SharedMemory::RARELY,
		threads::IfUnmet::START_ANYWAY, 0xC0000000) == threads::FAILED);
	t::check("bad Work refused", threads::start(reinterpret_cast<std::uintptr_t>(&t::count), 0, t::stack_top(), 7, 0, 0)
		== threads::FAILED);

	// placement that may not be met here: report only
	const auto near = t::start(t::exit_with, 7, threads::Work::HEAVY, threads::SharedMemory::OFTEN, threads::IfUnmet::FAIL);
	qos::runtime::println("threadtest: HEAVY OFTEN FAIL: {}", near == threads::FAILED ? "not met" : "started");
	if (near != threads::FAILED) {
		t::check("it exits with 7", t::join(near) == 7);
	}

	const auto forever = t::start(t::yields_forever, 0, threads::Work::LIGHT, threads::SharedMemory::RARELY, threads::IfUnmet::START_ANYWAY);
	t::check("a thread left running", forever != threads::FAILED);
	qos::runtime::println("threadtest: {} checks, {} failed", t::checks, t::failed);
	return t::failed == 0 ? 0 : 1;
}
