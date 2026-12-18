// copytest: what is QOS's own about a copy of a program (the system call
// COPY_PROGRAM, qos::runtime::copy; forktest has what every fork does): the
// limits, refused before anything is copied, with threads, pages of
// MAP_PAGES, and that all of its memory comes back. Prints each check; the
// exit code is the number that failed.
#include "qos/modules/memory.h"
#include "qos/modules/threads.h"
#include "qos/runtime/pages.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/stream.h"
#include "qos/runtime/system_call.h"
#include "qos/runtime/thread_storage.h"

#include <cstdint>
#include <cstdlib>
#include <span>
#include <string_view>
#include <sys/resource.h>
#include <unistd.h>
#include <vector>

namespace copytest::detail {

constexpr std::uintptr_t PLACE = 0x08000000;
constexpr std::uint32_t TURNS = 100;

alignas(16) char stack[8192];
std::uint32_t failed;

void check(const std::string_view what, const bool ok)
{
	failed += ok ? 0 : 1;
	qos::runtime::println("copytest: {} {}", what, ok ? "ok" : "FAILED");
	qos::runtime::stream::out().flush();
}

std::uint32_t exit_code_of(const std::uint32_t program)
{
	for (;;) {
		const auto state = qos::runtime::status(program);
		if (state.status != qos::run::Status::RUNNING) {
			return state.exit_code;
		}
		qos::runtime::rest(500);
	}
}

// A copy that runs function and exits with its result; that, or minus why
// there was no copy
template <typename Function>
std::int64_t in_copy(const Function function)
{
	const auto copy = qos::runtime::copy(qos::run::Sharing::ALLOWED);
	if (!copy) {
		return -static_cast<std::int64_t>(copy.error());
	}
	if (*copy == 0) {
		_exit(static_cast<int>(function()));
	}
	return exit_code_of(*copy);
}

constexpr std::int64_t refused(const qos::run::Result why) { return -static_cast<std::int64_t>(why); }

bool set_current(const int resource, const rlim_t current, rlimit &before)
{
	if (getrlimit(resource, &before) != 0) {
		return false;
	}
	const rlimit changed{current, before.rlim_max};
	return setrlimit(resource, &changed) == 0;
}

rlim_t current_of(const int resource)
{
	rlimit limit{};
	getrlimit(resource, &limit);
	return limit.rlim_cur;
}

// A thread started here (argument: its block of thread-local storage, as
// every thread that calls into the runtime or the C library needs)
void copies_itself(const std::uintptr_t thread_pointer)
{
	qos::runtime::thread_storage::use(thread_pointer);
	const auto copy = qos::runtime::copy(qos::run::Sharing::ALLOWED);
	if (copy && *copy == 0) {
		_exit(0);
	}
	threads::exit(copy ? 0 : static_cast<std::uint32_t>(copy.error()));
}

} // namespace copytest::detail

int main()
{
	namespace t = copytest::detail;
	using qos::run::Result;
	rlimit before{};

	t::check("a copy", t::in_copy([] { return 5; }) == 5);

	// RLIMIT_NPROC: the family, this program included
	t::check("the limit of programs is there", t::current_of(RLIMIT_NPROC) >= 2);
	t::check("set to 1", t::set_current(RLIMIT_NPROC, 1, before));
	t::check("then none", t::in_copy([] { return 0; }) == t::refused(Result::OVER_LIMIT));
	// how many run already: who started this one counts too
	rlim_t family = 1;
	while (family < before.rlim_max && t::in_copy([] { return 0; }) != 0) {
		++family;
		const rlimit higher{family, before.rlim_max};
		setrlimit(RLIMIT_NPROC, &higher);
	}
	--family;
	const auto room_for_two = family + 2;
	qos::runtime::println("copytest: family of {}", family);
	t::check("set to two more", setrlimit(RLIMIT_NPROC, &before) == 0 && t::set_current(RLIMIT_NPROC, room_for_two, before));
	std::vector<std::uint32_t> waiting;
	auto copy = qos::runtime::copy(qos::run::Sharing::ALLOWED);
	while (copy && *copy != 0 && waiting.size() < 20) {
		waiting.push_back(*copy);
		copy = qos::runtime::copy(qos::run::Sharing::ALLOWED);
	}
	if (copy && *copy == 0) {
		qos::runtime::rest(100000);
		qos::runtime::rest(100000);
		qos::runtime::rest(100000);
		_exit(0);
	}
	t::check("two beside it, not a third", waiting.size() == 2 && !copy && copy.error() == Result::OVER_LIMIT);
	for (const auto program : waiting) {
		t::exit_code_of(program);
	}
	t::check("again once those ended", t::in_copy([] { return 6; }) == 6);
	// a copy's copies count for the same family: this one, the copy and one more
	t::check("a copy can't get round it", t::in_copy([] {
		const auto first = qos::runtime::copy(qos::run::Sharing::ALLOWED);
		if (first && *first == 0) {
			qos::runtime::rest(100000);
			qos::runtime::rest(100000);
			_exit(0);
		}
		const auto second = qos::runtime::copy(qos::run::Sharing::ALLOWED);
		if (second && *second == 0) {
			_exit(0);
		}
		return first && !second && second.error() == Result::OVER_LIMIT ? 1 : 2;
	}) == 1);
	t::check("it has the original's limits", t::in_copy([] { return t::current_of(RLIMIT_NPROC); }) == static_cast<std::int64_t>(room_for_two));
	qos::runtime::rest(100000);
	qos::runtime::rest(100000);
	qos::runtime::rest(100000);
	t::check("set back", setrlimit(RLIMIT_NPROC, &before) == 0);

	// Memory
	auto *const big = static_cast<char *>(std::malloc(8 * 1024 * 1024));
	t::check("8MB of heap", big != nullptr && (big[5000000] = 'b') == 'b');
	t::check("RLIMIT_DATA below what it has: no copy", t::set_current(RLIMIT_DATA, 1024 * 1024, before)
		&& t::in_copy([] { return 0; }) == t::refused(Result::NO_MEMORY));
	setrlimit(RLIMIT_DATA, &before);
	t::check("RLIMIT_AS below what it has: no copy", t::set_current(RLIMIT_AS, 4 * 1024 * 1024, before)
		&& t::in_copy([] { return 0; }) == t::refused(Result::NO_MEMORY));
	setrlimit(RLIMIT_AS, &before);
	t::check("with room again", t::in_copy([big] { return big[5000000] == 'b' ? 1 : 2; }) == 1);
	t::check("its heap grows under the limits too", t::in_copy([] {
		rlimit own{};
		return t::set_current(RLIMIT_DATA, 16 * 1024 * 1024, own) && std::malloc(32 * 1024 * 1024) == nullptr ? 1 : 2;
	}) == 1);
	std::free(big);

	// Pages the program mapped itself: the copy's own, and still such
	using Protection = qos::syscall::Protection;
	auto &word = *reinterpret_cast<std::uint32_t *>(t::PLACE);
	t::check("pages of its own", qos::runtime::map_pages(t::PLACE, 2) && (word = 7) == 7
		&& qos::runtime::protect_pages(t::PLACE, 1, Protection::READ_ONLY));
	t::check("read only in the copy too", t::in_copy([&word] { word = 8; return 1; }) == 139);
	t::check("the copy may change and give back its own", t::in_copy([&word] {
		return word == 7 && qos::runtime::protect_pages(t::PLACE, 1, Protection::WRITABLE) && (word = 9) == 9
			&& qos::runtime::unmap_pages(t::PLACE, 2) ? 1 : 2;
	}) == 1);
	t::check("the original's are as they were", word == 7 && qos::runtime::unmap_pages(t::PLACE, 2));

	// Threads
	const auto block = qos::runtime::thread_storage::make(reinterpret_cast<std::uintptr_t>(t::stack + sizeof(t::stack)));
	const auto thread = threads::start(reinterpret_cast<std::uintptr_t>(&t::copies_itself),
		reinterpret_cast<void *>(block.thread_pointer),
		block.low / 16 * 16, static_cast<std::uint32_t>(threads::Work::LIGHT),
		static_cast<std::uint32_t>(threads::SharedMemory::RARELY), static_cast<std::uint32_t>(threads::IfUnmet::START_ANYWAY));
	std::uint32_t answer = 0;
	t::check("refused with threads", thread != threads::FAILED
		&& threads::join(thread, std::span<char>{reinterpret_cast<char *>(&answer), sizeof(answer)})
		&& answer == static_cast<std::uint32_t>(Result::INVALID));
	t::check("allowed once they ended", t::in_copy([] { return 4; }) == 4);

	// All of it comes back
	t::in_copy([] { return 0; });
	const auto free_before = memory::free_frames();
	std::uint32_t right = 0;
	for (std::uint32_t turn = 0; turn < t::TURNS; ++turn) {
		right += t::in_copy([turn] { return turn % 100; }) == turn % 100 ? 1 : 0;
	}
	t::check("100 copies", right == t::TURNS);
	t::check("their memory is free again", memory::free_frames() + 600 > free_before);	// the last one's is freed with the next start
	qos::runtime::println("copytest: {} failed", t::failed);
	return static_cast<int>(t::failed);
}
