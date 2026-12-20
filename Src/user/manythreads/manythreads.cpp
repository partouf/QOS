// manythreads: more threads at once than QKernel's tables once held (64
// threads, 32 tasks per shared core; now they grow, Docs/Threads.md).
// Starts THREADS threads as tasks on the shared core (LIGHT), each on a
// stack of this program's, each waiting on one word (threads::wait_while)
// until all have started; then wakes them and joins every one. Prints each
// check; the exit code is the number that failed.
#include "qos/modules/threads.h"
#include "qos/runtime/print.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/stream.h"

#include <atomic>
#include <cstdint>
#include <span>
#include <string_view>

namespace manythreads::detail {

constexpr std::uint32_t THREADS = 100;
constexpr std::uint32_t STACK_BYTES = 16384;
constexpr std::uint32_t DONE = 0x600D;	// a thread's exit value when it saw the word change
constexpr std::uint32_t REST_MICROSECONDS = 1000;

alignas(16) char stacks[THREADS][STACK_BYTES];
std::uint32_t go;	// 0 until every thread started: what they wait on
std::atomic<std::uint32_t> waiting;
std::uint32_t failed;

void check(const std::string_view what, const bool ok)
{
	failed += ok ? 0 : 1;
	qos::runtime::println("manythreads: {} {}", what, ok ? "ok" : "FAILED");
	qos::runtime::stream::out().flush();
}

void wait_for_go(std::uintptr_t)
{
	waiting.fetch_add(1, std::memory_order_acq_rel);
	while (std::atomic_ref<std::uint32_t>{go}.load(std::memory_order_acquire) == 0) {
		static_cast<void>(threads::wait_while(reinterpret_cast<std::uintptr_t>(&go), 0, 0));
	}
	threads::exit(DONE);
}

std::uint32_t join(const std::uint32_t thread)
{
	std::uint32_t value = 0;
	return threads::join(thread, std::span<char>{reinterpret_cast<char *>(&value), sizeof(value)}) ? value
		: threads::FAILED;
}

} // namespace manythreads::detail

int main()
{
	namespace detail = manythreads::detail;
	std::uint32_t ids[detail::THREADS];
	std::uint32_t started = 0;
	for (std::uint32_t i = 0; i < detail::THREADS; ++i) {
		const auto top = reinterpret_cast<std::uintptr_t>(detail::stacks[i] + detail::STACK_BYTES);
		ids[i] = threads::start(reinterpret_cast<std::uintptr_t>(&detail::wait_for_go), reinterpret_cast<void *>(1), top, 0,
			static_cast<std::uint32_t>(threads::Work::LIGHT), static_cast<std::uint32_t>(threads::SharedMemory::RARELY),
			static_cast<std::uint32_t>(threads::IfUnmet::START_ANYWAY));
		started += ids[i] != threads::FAILED ? 1 : 0;
	}
	qos::runtime::println("manythreads: {} of {} started", started, detail::THREADS);
	detail::check("every thread started", started == detail::THREADS);
	while (detail::waiting.load(std::memory_order_acquire) < started) {
		qos::runtime::rest(detail::REST_MICROSECONDS);	// the threads' turn on the shared core
	}
	detail::check("all of them waiting at once", detail::waiting.load(std::memory_order_acquire) == started);
	std::atomic_ref<std::uint32_t>{detail::go}.store(1, std::memory_order_release);
	static_cast<void>(threads::wake_waiting(reinterpret_cast<std::uintptr_t>(&detail::go), detail::THREADS));
	std::uint32_t joined = 0;
	for (std::uint32_t i = 0; i < detail::THREADS; ++i) {
		joined += ids[i] != threads::FAILED && detail::join(ids[i]) == detail::DONE ? 1 : 0;
	}
	detail::check("every thread woken and joined", joined == started);
	qos::runtime::println("manythreads: {} failed", detail::failed);
	return static_cast<int>(detail::failed);
}
