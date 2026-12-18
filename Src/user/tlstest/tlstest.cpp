// tlstest: thread-local storage in programs (thread_local, __thread; the
// runtime's qos/runtime/thread_storage.h, Docs/Threads.md "Native TLS"):
// zeroed and initialised variables, one aligned to 64 bytes, a big one, one
// from another file, in the main thread, in POSIX threads (each its own,
// from the template, not from the thread that started it), objects with a
// constructor and a destructor per thread, a thread started with
// threads::start that makes its own block, and a copy of the program
// (fork). Prints each check; the exit code is the number that failed.
#include "elsewhere.h"

#include "qos/modules/threads.h"
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"
#include "qos/runtime/thread_storage.h"

#include <errno.h>
#include <pthread.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

namespace tlstest::detail {

constexpr int THREADS = 4;
constexpr std::size_t BIG_BYTES = 65536;
constexpr std::size_t ALIGNMENT = 64;
constexpr std::size_t NATIVE_STACK_BYTES = BIG_BYTES + 65536;	// its block is at the top
constexpr std::uintptr_t STACK_ALIGNMENT = 16;

// The thread-local variables: .tbss (zeroed) and .tdata (initialised)
thread_local std::uint32_t zeroed[64];
thread_local int answer = 42;
thread_local char text[16] = "tlstest";
thread_local double ratio = 1.5;
alignas(ALIGNMENT) thread_local std::byte aligned[ALIGNMENT];
thread_local std::uint8_t big[BIG_BYTES];
__thread std::uint32_t c_style = 0x51A5;

// An object per thread: made on its first use in a thread, destroyed at the
// thread's end
std::atomic<int> constructed;
std::atomic<int> destroyed;

struct Counted {
	int value = 5;

	Counted() { ++constructed; }
	~Counted() { ++destroyed; }
};
thread_local Counted counted;

int checks;
int failed;

void check(const std::string_view what, const bool ok)
{
	++checks;
	failed += ok ? 0 : 1;
	qos::runtime::println("tlstest: {} {}", what, ok ? "ok" : "FAILED");
	qos::runtime::stream::out().flush();
}

// Through a volatile: the compiler would take the variable's alignment for
// granted, fold the check and drop the variable
bool is_aligned(const void *address, const std::size_t alignment)
{
	const void *volatile where = address;
	return reinterpret_cast<std::uintptr_t>(where) % alignment == 0;
}

// As a thread finds them at its start: the template's values
bool are_fresh()
{
	return std::ranges::all_of(zeroed, [](const std::uint32_t word) { return word == 0; }) && answer == 42
		&& std::string_view{text} == "tlstest" && ratio == 1.5 && c_style == 0x51A5
		&& big[0] == 0 && big[BIG_BYTES - 1] == 0 && tlstest::elsewhere::value == 7
		&& tlstest::elsewhere::address() == &tlstest::elsewhere::value && is_aligned(aligned, ALIGNMENT);
}

// Give each a value of the thread's own
void mark(const int mark)
{
	zeroed[63] = static_cast<std::uint32_t>(mark);
	answer = mark;
	text[0] = static_cast<char>('a' + mark);
	ratio = mark;
	big[BIG_BYTES - 1] = static_cast<std::uint8_t>(mark);
	c_style = static_cast<std::uint32_t>(mark);
	tlstest::elsewhere::value = mark;
	errno = 1000 + mark;
}

bool is_marked(const int mark)
{
	return zeroed[63] == static_cast<std::uint32_t>(mark) && answer == mark && text[0] == static_cast<char>('a' + mark)
		&& ratio == mark && big[BIG_BYTES - 1] == static_cast<std::uint8_t>(mark)
		&& c_style == static_cast<std::uint32_t>(mark) && tlstest::elsewhere::value == mark && errno == 1000 + mark;
}

void rest_a_little()
{
	const timespec time{.tv_sec = 0, .tv_nsec = 10000000};
	nanosleep(&time, nullptr);
}

// What each POSIX thread found
struct Seen {
	bool was_fresh;
	bool kept_its_own;
	bool had_its_object;
	const int *answer;
	const std::uint8_t *big;
};
Seen seen[THREADS];

void *in_thread(void *argument)
{
	const auto index = static_cast<int>(reinterpret_cast<std::uintptr_t>(argument));
	auto &mine = seen[index];
	mine.was_fresh = are_fresh();
	mine.had_its_object = counted.value == 5;
	mark(10 + index);
	rest_a_little();	// the others mark theirs meanwhile
	mine.kept_its_own = is_marked(10 + index);
	mine.answer = &answer;
	mine.big = big;
	return nullptr;
}

// A thread of threads::start, with a block it makes itself (argument: its
// thread pointer); no C library in it: its errno would be the main thread's
void in_native_thread(const std::uintptr_t thread_pointer)
{
	qos::runtime::thread_storage::use(thread_pointer);
	const bool is_fresh = answer == 42 && tlstest::elsewhere::value == 7 && big[BIG_BYTES - 1] == 0
		&& is_aligned(aligned, ALIGNMENT);
	answer = 77;
	threads::exit(is_fresh && answer == 77 ? 0 : 1);
}

alignas(STACK_ALIGNMENT) char native_stack[NATIVE_STACK_BYTES];

} // namespace tlstest::detail

int main()
{
	namespace t = tlstest::detail;

	// The main thread
	t::check("the main thread's start: zeroed, initialised, aligned, from another file", t::are_fresh());
	t::mark(1);
	t::check("its own values", t::is_marked(1));
	t::check("a 64KB variable", t::big[t::BIG_BYTES - 1] == 1 && t::big[0] == 0);

	// POSIX threads, each with its own from the template
	pthread_t threads_started[t::THREADS];
	bool are_started = true;
	for (int i = 0; i < t::THREADS; ++i) {
		are_started = pthread_create(&threads_started[i], nullptr, t::in_thread,
			reinterpret_cast<void *>(static_cast<std::uintptr_t>(i))) == 0 && are_started;
	}
	for (auto thread : threads_started) {
		pthread_join(thread, nullptr);
	}
	t::check("threads started", are_started);
	t::check("each starts with the template's, not the main thread's",
		std::ranges::all_of(t::seen, [](const t::Seen &seen) { return seen.was_fresh; }));
	t::check("each keeps its own beside the others",
		std::ranges::all_of(t::seen, [](const t::Seen &seen) { return seen.kept_its_own; }));
	const int *answers[t::THREADS + 1] = {&t::answer};
	for (int i = 0; i < t::THREADS; ++i) {
		answers[i + 1] = t::seen[i].answer;
	}
	std::ranges::sort(answers);
	t::check("each at its own address", std::ranges::adjacent_find(answers) == std::end(answers));
	t::check("a big one each", std::ranges::none_of(t::seen, [](const t::Seen &seen) { return seen.big == t::big; }));
	t::check("the main thread's unchanged", t::is_marked(1));
	t::check("an object per thread, made on first use",
		std::ranges::all_of(t::seen, [](const t::Seen &seen) { return seen.had_its_object; })
			&& t::constructed.load() == t::THREADS);
	t::check("destroyed at each thread's end", t::destroyed.load() == t::THREADS);

	// A thread of threads::start with a block it makes itself
	const auto block = qos::runtime::thread_storage::make(
		reinterpret_cast<std::uintptr_t>(t::native_stack + sizeof(t::native_stack)));
	const auto native = threads::start(reinterpret_cast<std::uintptr_t>(&t::in_native_thread),
		reinterpret_cast<void *>(block.thread_pointer),
		block.low / t::STACK_ALIGNMENT * t::STACK_ALIGNMENT, static_cast<std::uint32_t>(threads::Work::LIGHT),
		static_cast<std::uint32_t>(threads::SharedMemory::RARELY), static_cast<std::uint32_t>(threads::IfUnmet::START_ANYWAY));
	std::uint32_t native_result = 1;
	t::check("a thread of threads::start with a block of its own", native != threads::FAILED
		&& threads::join(native, std::span<char>{reinterpret_cast<char *>(&native_result), sizeof(native_result)})
		&& native_result == 0 && t::answer == 1);

	// A copy: the same values, at the same addresses
	t::mark(2);
	const int *before = &t::answer;
	const auto child = fork();
	if (child == 0) {
		_exit(t::is_marked(2) && &t::answer == before ? 0 : 1);
	}
	int status = 0;
	t::check("a copy (fork) has the original's", child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status)
		&& WEXITSTATUS(status) == 0);
	t::check("and the original keeps its own", t::is_marked(2));

	qos::runtime::println("tlstest: {} checks, {} failed", t::checks, t::failed);
	return t::failed;
}
