// pagestest: the system calls MAP_PAGES and PROTECT_PAGES
// and UNMAP_PAGES (qos/runtime/pages.h): what they give, and above all what they refuse:
// every page the program didn't map itself (its own code, data, heap, stack
// and libraries, which QKernel mapped, and QKernel's), also as part of a
// range that begins well, and a program with threads. Each refusal must
// leave everything as it was. A thread tries what must fault: 139. Prints
// each check; the exit code is the number that failed.
#include "qos/modules/memory.h"
#include "qos/modules/threads.h"
#include "qos/runtime/heap.h"
#include "qos/runtime/pages.h"
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"
#include "qos/runtime/system_call.h"

#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

namespace pagestest::detail {

using qos::syscall::Protection;

constexpr std::uintptr_t PLACE = 0x08000000;	// free in this program
constexpr std::uint32_t PAGES = 4;
constexpr std::uint32_t PAGE = qos::runtime::PAGE_SIZE;
constexpr std::uint32_t ENDED_SEGMENTATION = 139;

alignas(16) char stack[16384];
std::uint32_t failed;
std::uint32_t data_word = 1;
const volatile std::uint32_t constant_word = 2;

void check(const std::string_view what, const bool ok)
{
	failed += ok ? 0 : 1;
	qos::runtime::println("pagestest: {} {}", what, ok ? "ok" : "FAILED");
	qos::runtime::stream::out().flush();
}

constexpr std::uintptr_t page_of(const void *pointer)
{
	return reinterpret_cast<std::uintptr_t>(pointer) & ~std::uintptr_t{PAGE - 1};
}

std::uint32_t &word_at(const std::uintptr_t address) { return *reinterpret_cast<std::uint32_t *>(address); }

// Refused whatever is asked
bool is_refused(const std::uintptr_t page, const std::uint32_t count = 1)
{
	return !qos::runtime::protect_pages(page, count, Protection::READ_ONLY)
		&& !qos::runtime::protect_pages(page, count, Protection::WRITABLE)
		&& !qos::runtime::protect_pages(page, count, Protection::EXECUTABLE) && !qos::runtime::unmap_pages(page, count);
}

void writes_to(const std::uintptr_t address)
{
	word_at(address) = 0;
	threads::exit(0);
}

void calls(const std::uintptr_t address)
{
	reinterpret_cast<void (*)()>(address)();
	threads::exit(0);
}

void tries_to_protect(const std::uintptr_t address)
{
	threads::exit(qos::runtime::protect_pages(address, 1, Protection::READ_ONLY) || qos::runtime::unmap_pages(address, 1) ? 1 : 0);
}

// What a thread running entry(address) ends with; on this program's own
// memory as its stack, not one of QKernel's
std::uint32_t result_of(void (*entry)(std::uintptr_t), const std::uintptr_t address)
{
	const auto thread = threads::start(reinterpret_cast<std::uintptr_t>(entry), reinterpret_cast<void *>(address),
		reinterpret_cast<std::uintptr_t>(stack + sizeof(stack)), 0, static_cast<std::uint32_t>(threads::Work::LIGHT),
		static_cast<std::uint32_t>(threads::SharedMemory::RARELY), static_cast<std::uint32_t>(threads::IfUnmet::START_ANYWAY));
	std::uint32_t value = 0;
	return thread != threads::FAILED && threads::join(thread, std::span<char>{reinterpret_cast<char *>(&value), sizeof(value)})
		? value : threads::FAILED;
}

std::uintptr_t call_with_direction_set(const std::uintptr_t number, const std::uintptr_t a, const std::uintptr_t b, const std::uintptr_t c)
{
	std::uintptr_t result;
#if defined(__x86_64__)	// (the 64-bit image's registers: RDI, RSI, RDX)
	asm volatile("std\n\tint 0x80\n\tcld" : "=a"(result) : "a"(number), "D"(a), "S"(b), "d"(c) : "memory", "cc");
#else
	asm volatile("std\n\tint 0x80\n\tcld" : "=a"(result) : "a"(number), "b"(a), "c"(b), "d"(c) : "memory", "cc");
#endif
	return result;
}

} // namespace pagestest::detail

int main()
{
	namespace t = pagestest::detail;
	constexpr auto PAGE = t::PAGE;
	constexpr auto PLACE = t::PLACE;
	using Protection = qos::syscall::Protection;

	t::check("pages at an address of its choosing", qos::runtime::map_pages(PLACE, t::PAGES));
	t::check("zeroed and writable", t::word_at(PLACE) == 0 && (t::word_at(PLACE) = 0xC3) == 0xC3);	// ret
	t::check("not again there", !qos::runtime::map_pages(PLACE + PAGE, 1));
	t::check("not over its own code", !qos::runtime::map_pages(0x400000, 1));
	t::check("not in the heap's part", !qos::runtime::map_pages(0x10000000, 1) && !qos::runtime::map_pages(0x0FFFF000, 2));
	t::check("not in QKernel's", !qos::runtime::map_pages(0x00300000, 1) && !qos::runtime::map_pages(0xE0000000, 1));
	t::check("not unaligned, not none", !qos::runtime::map_pages(PLACE + 0x10001, 1) && !qos::runtime::map_pages(PLACE + 0x10000, 0));

	t::check("new pages aren't executable", t::result_of(t::calls, PLACE) == t::ENDED_SEGMENTATION);
	t::check("made executable", qos::runtime::protect_pages(PLACE, 1, Protection::EXECUTABLE));
	t::check("they run", t::result_of(t::calls, PLACE) == 0);
	t::check("and can't be written", t::result_of(t::writes_to, PLACE) == t::ENDED_SEGMENTATION);
	t::check("made read only", qos::runtime::protect_pages(PLACE, 1, Protection::READ_ONLY));
	t::check("can't be written", t::result_of(t::writes_to, PLACE) == t::ENDED_SEGMENTATION);
	t::check("don't run", t::result_of(t::calls, PLACE) == t::ENDED_SEGMENTATION);
	t::check("made writable again", qos::runtime::protect_pages(PLACE, 1, Protection::WRITABLE) && t::result_of(t::writes_to, PLACE) == 0);

	// Pages it didn't map
	const auto heap = std::make_unique<std::uint32_t[]>(4 * PAGE / sizeof(std::uint32_t));
	std::uint32_t on_stack = 3;
	t::check("refused: its own code", t::is_refused(t::page_of(reinterpret_cast<const void *>(&t::check))));
	t::check("refused: its constants (and GOT)", t::is_refused(t::page_of(const_cast<const std::uint32_t *>(&t::constant_word))));
	t::check("refused: its data", t::is_refused(t::page_of(&t::data_word)));
	t::check("refused: its heap", t::is_refused(t::page_of(heap.get())));
	t::check("refused: its stack", t::is_refused(t::page_of(&on_stack)));
	t::check("refused: the libraries' part", t::is_refused(0xD0000000));
	t::check("refused: the trampoline page", t::is_refused(0xDFFFF000));
	t::check("refused: QKernel", t::is_refused(0x00100000) && t::is_refused(0xE0000000) && t::is_refused(0xFFFFF000));
	t::check("refused: page 0", t::is_refused(0));
	t::check("refused: nothing there", t::is_refused(PLACE + 0x100000));
	t::check("refused: unaligned, none, too many", t::is_refused(PLACE + 1) && t::is_refused(PLACE, 0) && t::is_refused(PLACE, 0xFFFFFFFF)
		&& t::is_refused(PLACE, 0x100000));
	t::check("refused: an unknown protection", !qos::runtime::protect_pages(PLACE, 1, static_cast<Protection>(3)));

	// Own pages with one behind them that isn't there: all or nothing
	t::check("refused: a range that goes on past its pages", t::is_refused(PLACE, t::PAGES + 1));
	t::word_at(PLACE) = 5;
	t::check("and its own pages are unchanged", t::word_at(PLACE) == 5);
	// after all these refusals these must still work
	t::data_word = 4;
	heap[0] = 5;
	on_stack = 6;
	t::check("its data, heap and stack are unchanged", t::data_word + heap[0] + on_stack == 15);
	t::check("its code still can't be written", t::result_of(t::writes_to, t::page_of(reinterpret_cast<const void *>(&t::check)))
		== t::ENDED_SEGMENTATION);
	t::check("its constants neither", t::result_of(t::writes_to, t::page_of(const_cast<const std::uint32_t *>(&t::constant_word)))
		== t::ENDED_SEGMENTATION);

	t::check("refused: while it has a thread", t::result_of(t::tries_to_protect, PLACE) == 0);
	t::check("allowed once that ended", qos::runtime::protect_pages(PLACE, t::PAGES, Protection::READ_ONLY));

	// Giving back
	t::check("the second page given back", qos::runtime::unmap_pages(PLACE + PAGE, 1));
	t::check("it isn't there any more", t::result_of(t::writes_to, PLACE + PAGE) == t::ENDED_SEGMENTATION);
	t::check("its neighbours are, with what is in them", t::word_at(PLACE) == 5 && t::word_at(PLACE + 2 * PAGE) == 0);
	t::check("refused: again, or a range with it", t::is_refused(PLACE + PAGE) && t::is_refused(PLACE, t::PAGES));
	t::check("mapped there again: zeroed and writable", qos::runtime::map_pages(PLACE + PAGE, 1) && t::word_at(PLACE + PAGE) == 0
		&& (t::word_at(PLACE + PAGE) = 9) == 9);
	t::check("all given back", qos::runtime::unmap_pages(PLACE, t::PAGES));
	const auto free_before = memory::free_frames();
	bool all_worked = true;
	for (int turn = 0; turn < 200; ++turn) {	// 1.6GB in all: only if each turn's memory comes back
		all_worked = all_worked && qos::runtime::map_pages(PLACE, 2048) && t::word_at(PLACE + 2047 * PAGE) == 0
			&& (t::word_at(PLACE + 2047 * PAGE) = 7) == 7 && qos::runtime::unmap_pages(PLACE, 2048);
	}
	t::check("200 times 8MB, every time zeroed", all_worked);
	t::check("and the memory is free again", memory::free_frames() + 64 > free_before);	// its page tables stay; others run too

	// The direction flag is the program's: QKernel, entered with it set, must
	// not fill or copy backwards
	constexpr std::uint32_t FILL = 0x5A5A5A5A;
	auto *const first = static_cast<std::uint32_t *>(qos::runtime::grow_heap(1));
	constexpr std::uint32_t WORDS = t::PAGE / sizeof(std::uint32_t);
	for (std::uint32_t i = 0; first != nullptr && i < WORDS; ++i) {
		first[i] = FILL;
	}
	const auto *const second = reinterpret_cast<const std::uint32_t *>(
		t::call_with_direction_set(qos::syscall::GROW_HEAP, 1, 0, 0));
	bool is_right = first != nullptr && second == first + WORDS;
	for (std::uint32_t i = 0; is_right && i < WORDS; ++i) {
		is_right = first[i] == FILL && second[i] == 0;
	}
	t::check("a call with the direction flag set fills forwards", is_right);
	std::int64_t time = -1;
	t::check("and copies", t::call_with_direction_set(qos::syscall::CLOCK, qos::syscall::MONOTONIC_CLOCK,
		reinterpret_cast<std::uintptr_t>(&time), 0) == 0 && time > 0);
	qos::runtime::println("pagestest: {} failed", t::failed);
	return static_cast<int>(t::failed);
}
