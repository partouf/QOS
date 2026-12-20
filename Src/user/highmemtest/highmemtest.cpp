// highmemtest: a 64-bit program's pages above 4GB (qos/kernel/paging.h,
// HIGH_USER_START..HIGH_USER_END; Docs/LongMode.md). MAP_PAGES there (at
// 4GB, at 1TB and below the end: new PML4 entries), the pages zeroed and
// writable, code run there, a system call and a module call writing into
// them, what must be refused (past the end, non-canonical), UNMAP_PAGES; a
// copy of the program (COPY_PROGRAM) has them with what was written; and
// copies that end one after another give their frames back. Prints each
// check; the exit code is the number that failed. In a 32-bit program only
// a line that there is nothing to test.
#include "qos/modules/memory.h"
#include "qos/modules/programs.h"
#include "qos/runtime/pages.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/stream.h"
#include "qos/runtime/system_call.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace highmemtest::detail {

using qos::syscall::Protection;

constexpr std::uint32_t PAGE = qos::runtime::PAGE_SIZE;
constexpr std::uint32_t CHILD_FAILED = 1;
constexpr std::uint32_t REST_MICROSECONDS = 1000;
constexpr std::uint32_t COPIES = 4;
constexpr std::uint32_t COPY_PAGES = 64;
constexpr std::uint32_t FRAMES_TOLERATED = 8;	// what else may change meanwhile (the kernel heap, tables)
std::uint32_t failed;

void check(const std::string_view what, const bool ok)
{
	failed += ok ? 0 : 1;
	qos::runtime::println("highmemtest: {} {}", what, ok ? "ok" : "FAILED");
	qos::runtime::stream::out().flush();
}

#if defined(__x86_64__)
constexpr std::uintptr_t AT_4GB = 0x100000000;
constexpr std::uintptr_t AT_1TB = 0x10000000000;
constexpr std::uintptr_t END = 0x0000800000000000;	// paging::HIGH_USER_END
constexpr std::uintptr_t LAST = END - PAGE;
constexpr std::uint64_t MARK = 0x0123456789ABCDEF;

volatile std::uint64_t &word_at(const std::uintptr_t address)
{
	return *reinterpret_cast<volatile std::uint64_t *>(address);
}

// The copy's or a run's exit code once it ended
std::uint32_t wait_for(const std::uint32_t program)
{
	for (;;) {
		const auto status = qos::runtime::status(program);
		if (status.status != qos::run::Status::RUNNING) {
			return status.status == qos::run::Status::ENDED ? status.exit_code : CHILD_FAILED;
		}
		qos::runtime::rest(REST_MICROSECONDS);
	}
}

// In a copy: pages at 1TB, written, then the end (their frames go with it)
[[noreturn]] void copy_with_pages()
{
	const bool ok = qos::runtime::map_pages(AT_1TB + PAGE, COPY_PAGES);
	for (std::uint32_t i = 0; ok && i < COPY_PAGES; ++i) {
		word_at(AT_1TB + PAGE + std::uintptr_t{i} * PAGE) = i;
	}
	qos::runtime::exit(ok ? 0 : CHILD_FAILED);
}

void test()
{
	const bool has_pages = qos::runtime::map_pages(AT_4GB, 4);
	check("pages at 4GB", has_pages);
	if (!has_pages) {
		return;
	}
	const bool is_zeroed = word_at(AT_4GB) == 0 && word_at(AT_4GB + 3 * PAGE) == 0;
	word_at(AT_4GB) = MARK;
	check("zeroed and writable", is_zeroed && word_at(AT_4GB) == MARK);
	check("a page at 1TB (another PML4 entry)", qos::runtime::map_pages(AT_1TB, 1) && word_at(AT_1TB) == 0);
	const bool has_last = qos::runtime::map_pages(LAST, 1);
	if (has_last) {
		word_at(LAST) = MARK;
	}
	check("the last page below the end", has_last && word_at(LAST) == MARK);
	check("refused: again there", !qos::runtime::map_pages(AT_4GB + PAGE, 1));
	check("refused: past the end", !qos::runtime::map_pages(LAST - PAGE, 2) && !qos::runtime::map_pages(END, 1));
	check("refused: non-canonical", !qos::runtime::map_pages(0xFFFF800000000000, 1) && !qos::runtime::map_pages(0x0001000000000000, 1));
	check("refused: between the low range and 4GB", !qos::runtime::map_pages(0xF0000000, 1));

	// code there: ret
	word_at(AT_4GB + PAGE) = 0xC3;
	check("made executable", qos::runtime::protect_pages(AT_4GB + PAGE, 1, Protection::EXECUTABLE));
	reinterpret_cast<void (*)()>(AT_4GB + PAGE)();
	check("it runs", true);

	// the kernel writes there: a system call, a module call (a span)
	auto &time = *reinterpret_cast<std::int64_t *>(AT_4GB + 2 * PAGE);
	check("a system call writes there (CLOCK)", qos::runtime::system_call(qos::syscall::CLOCK, qos::syscall::MONOTONIC_CLOCK,
		reinterpret_cast<std::uintptr_t>(&time)) == 0 && time > 0);
	auto &info = *reinterpret_cast<programs::Info *>(AT_4GB + 3 * PAGE);
	bool has_info = false;
	const auto places = programs::places();
	for (std::uint32_t place = 0; place < places && !has_info; ++place) {
		has_info = programs::info(place, info) && info.number != 0;
	}
	check("a module call writes there (programs::info)", has_info);

	// a copy has them
	const auto copy = qos::runtime::copy(qos::run::Sharing::ALLOWED);
	if (copy && *copy == 0) {
		qos::runtime::exit(word_at(AT_4GB) == MARK && word_at(LAST) == MARK && word_at(AT_1TB) == 0 ? 0 : CHILD_FAILED);
	}
	check("a copy has them, with what was written", copy && wait_for(*copy) == 0);

	check("unmapped", qos::runtime::unmap_pages(AT_1TB, 1) && qos::runtime::unmap_pages(LAST, 1));
	check("and mapped again: zeroed", qos::runtime::map_pages(LAST, 1) && word_at(LAST) == 0);

	// copies with pages above 4GB, one after another: each is freed at the
	// next start, so the free frames stay level
	std::uint32_t frames[COPIES] = {};
	bool all_ran = true;
	for (std::uint32_t i = 0; i < COPIES; ++i) {
		const auto child = qos::runtime::copy(qos::run::Sharing::ALLOWED);
		if (child && *child == 0) {
			copy_with_pages();
		}
		all_ran = all_ran && child && wait_for(*child) == 0;
		frames[i] = memory::free_frames();
	}
	check("copies with pages above 4GB ran", all_ran);
	const auto drift = frames[1] > frames[COPIES - 1] ? frames[1] - frames[COPIES - 1] : frames[COPIES - 1] - frames[1];
	qos::runtime::println("highmemtest: free frames after the copies: {} {} {} {}", frames[0], frames[1], frames[2], frames[3]);
	check("their frames given back", drift <= FRAMES_TOLERATED);
}
#endif

} // namespace highmemtest::detail

int main()
{
#if defined(__x86_64__)
	highmemtest::detail::test();
#else
	qos::runtime::println("highmemtest: a 32-bit program has no pages above 4GB");
#endif
	qos::runtime::println("highmemtest: {} failed", highmemtest::detail::failed);
	return static_cast<int>(highmemtest::detail::failed);
}
