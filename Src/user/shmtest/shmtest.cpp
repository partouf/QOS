// shmtest [reader TOKEN TOKEN]: memory shared between programs (TOKEN and
// MAP_PAGES with a token, qos/runtime/pages.h, Docs/SharedMemory.md). A
// block made, mapped, mapped twice, refused where it must be (an unknown
// token, the wrong size, a part unmapped, executable); tokens derived and
// handed to another program (this one as reader), which claims them, sees
// the creator's writes and writes back through a writable one; the block
// grown; shared with a copy (COPY_PROGRAM); every frame back at the end.
// Prints each check; the exit code is the number that failed.
#include "qos/abi/run.h"
#include "qos/modules/memory.h"
#include "qos/runtime/pages.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/stream.h"

#include <charconv>
#include <cstdint>
#include <string_view>
#include <unistd.h>

namespace shmtest::detail {

using qos::runtime::SharedMapping;
using qos::syscall::Protection;

constexpr std::uint32_t PAGE = qos::runtime::PAGE_SIZE;
constexpr std::uint32_t PAGES = 4;
constexpr std::uint32_t GROWN = 6;
constexpr std::uint32_t BIG = 256;
constexpr std::uint32_t ROUNDS = 3;
constexpr std::uint32_t QUIET_LOOK = 200000;	// microseconds
constexpr std::uint32_t QUIET_LOOKS = 20;	// 4 s
// free in this program, room after each to grow
constexpr std::uintptr_t FIRST = 0x09000000;
constexpr std::uintptr_t SECOND = 0x0A000000;
constexpr std::uintptr_t THIRD = 0x0B000000;
constexpr std::uintptr_t FOURTH = 0x0C000000;
constexpr std::uint32_t NEVER_A_TOKEN = 999;	// below the smallest
constexpr std::uint32_t MARK = 0x5EED0000;
constexpr std::uint32_t ANSWER = 0xA115EA;
constexpr std::string_view SELF = "data/test/shmtest";

std::uint32_t failed;

void check(const std::string_view what, const bool ok)
{
	failed += ok ? 0 : 1;
	qos::runtime::println("shmtest: {} {}", what, ok ? "ok" : "FAILED");
	qos::runtime::stream::out().flush();
}

volatile std::uint32_t &word_at(const std::uintptr_t address) { return *reinterpret_cast<volatile std::uint32_t *>(address); }

// Each page's first word: MARK + its index
void mark(const std::uintptr_t address, const std::uint32_t pages)
{
	for (std::uint32_t i = 0; i < pages; ++i) {
		word_at(address + i * PAGE) = MARK + i;
	}
}

bool is_marked(const std::uintptr_t address, const std::uint32_t pages)
{
	for (std::uint32_t i = 0; i < pages; ++i) {
		if (word_at(address + i * PAGE) != MARK + i) {
			return false;
		}
	}
	return true;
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

std::uint32_t number_of(const std::string_view text)
{
	std::uint32_t number = 0;
	std::from_chars(text.data(), text.data() + text.size(), number);
	return number;
}

// The other program: maps what it was given, checks, writes back
int reader(const std::uint32_t read_only, const std::uint32_t writable)
{
	check("reader: the read-only token maps", qos::runtime::map_shared_pages(THIRD, PAGES, read_only) == SharedMapping::MAPPED);
	check("reader: sees the creator's writes", is_marked(THIRD, PAGES));
	check("reader: can't make it writable", !qos::runtime::protect_pages(THIRD, PAGES, Protection::WRITABLE));
	check("reader: can't grow it", qos::runtime::map_shared_pages(THIRD, GROWN, read_only) == SharedMapping::REFUSED);
	check("reader: the writable token maps", qos::runtime::map_shared_pages(FOURTH, PAGES, writable) == SharedMapping::MAPPED);
	word_at(FOURTH + PAGE) = ANSWER;
	check("reader: its write shows in its other mapping", word_at(THIRD + PAGE) == ANSWER);
	check("reader: can't derive from a derived token", qos::runtime::derive_token(writable, Protection::READ_ONLY) == 0);
	check("reader: a token it never maps", qos::runtime::make_token() != 0);
	// its mappings and that token go with its end
	return static_cast<int>(failed);
}

int test()
{
	const auto token = qos::runtime::make_token();
	check("a token", token >= 1000 && token <= 0x7FFFFFFF);
	check("an unknown token is refused",
		qos::runtime::map_shared_pages(FIRST, PAGES, NEVER_A_TOKEN) == SharedMapping::REFUSED);
	check("the block gets its pages", qos::runtime::map_shared_pages(FIRST, PAGES, token) == SharedMapping::MAPPED);
	check("they are zeroed", word_at(FIRST) == 0 && word_at(FIRST + (PAGES - 1) * PAGE) == 0);
	mark(FIRST, PAGES);
	check("a second mapping of the wrong size is refused",
		qos::runtime::map_shared_pages(SECOND, PAGES - 1, token) == SharedMapping::REFUSED);
	check("a second mapping", qos::runtime::map_shared_pages(SECOND, PAGES, token) == SharedMapping::MAPPED);
	check("shows the same pages", is_marked(SECOND, PAGES));
	check("over taken pages is refused", qos::runtime::map_shared_pages(SECOND, PAGES, token) == SharedMapping::REFUSED);
	check("never executable", !qos::runtime::protect_pages(FIRST, 1, Protection::EXECUTABLE));
	const bool is_protected = qos::runtime::protect_pages(FIRST, 1, Protection::READ_ONLY)
		&& qos::runtime::protect_pages(FIRST, 1, Protection::WRITABLE);
	if (is_protected) {
		word_at(FIRST) = MARK;
	}
	check("read-only and back", is_protected && word_at(FIRST) == MARK);
	check("a part isn't unmapped", !qos::runtime::unmap_pages(FIRST, 2) && is_marked(FIRST, PAGES));

	// another program
	const auto read_only = qos::runtime::derive_token(token, Protection::READ_ONLY);
	const auto writable = qos::runtime::derive_token(token, Protection::WRITABLE);
	check("derived tokens", read_only != 0 && writable != 0 && read_only != token && writable != read_only);
	check("no executable token", qos::runtime::derive_token(token, Protection::EXECUTABLE) == 0);
	char read_only_text[12] = {};
	char writable_text[12] = {};
	std::to_chars(read_only_text, read_only_text + sizeof(read_only_text) - 1, read_only);
	std::to_chars(writable_text, writable_text + sizeof(writable_text) - 1, writable);
	const auto started = qos::runtime::run(SELF, {"reader", read_only_text, writable_text}, qos::run::Sharing::ALLOWED);
	check("the reader started", started.has_value());
	if (started) {
		check("the reader's checks", exit_code_of(*started) == 0);
	}
	check("its write shows here", word_at(FIRST + PAGE) == ANSWER);
	check("its tokens are claimed", qos::runtime::map_shared_pages(THIRD, PAGES, read_only) == SharedMapping::CLAIMED);

	// growing: the first mapping by two pages, the second follows
	check("the block grows", qos::runtime::map_shared_pages(FIRST, GROWN, token) == SharedMapping::MAPPED);
	check("the new pages are zeroed", word_at(FIRST + PAGES * PAGE) == 0 && word_at(FIRST + (GROWN - 1) * PAGE) == 0);
	word_at(FIRST + PAGES * PAGE) = ANSWER;
	check("the other mapping grows too", qos::runtime::map_shared_pages(SECOND, GROWN, token) == SharedMapping::MAPPED
		&& word_at(SECOND + PAGES * PAGE) == ANSWER);

	// a copy maps it where this program does
	const auto copy = qos::runtime::copy(qos::run::Sharing::ALLOWED);
	if (copy && *copy == 0) {
		word_at(SECOND + 2 * PAGE) = ANSWER;
		_exit(word_at(FIRST + PAGES * PAGE) == ANSWER ? 0 : 1);
	}
	check("a copy shares it", copy && exit_code_of(*copy) == 0 && word_at(FIRST + 2 * PAGE) == ANSWER);

	check("the mappings are given back", qos::runtime::unmap_pages(SECOND, GROWN) && qos::runtime::unmap_pages(FIRST, GROWN));
	check("then the token is gone", qos::runtime::map_shared_pages(FIRST, PAGES, token) == SharedMapping::REFUSED);
	// frames taken and given back by a block mapped twice: once no other
	// program takes frames (loading, reading the disk) for QUIET_LOOK, then
	// the fewest of ROUNDS; a leak shows in every round
	bool is_quiet = false;
	for (std::uint32_t look = 0; look < QUIET_LOOKS && !is_quiet; ++look) {
		const auto then = memory::free_frames();
		qos::runtime::rest(QUIET_LOOK);
		is_quiet = memory::free_frames() == then;
	}
	if (!is_quiet) {
		qos::runtime::println("shmtest: other programs kept taking frames: not counted");
		qos::runtime::println("shmtest: {} failed", failed);
		return static_cast<int>(failed);
	}
	std::uint32_t fewest_taken = 0xFFFFFFFF;
	std::uint32_t fewest_kept = 0xFFFFFFFF;
	bool is_mapped = true;
	for (std::uint32_t round = 0; round < ROUNDS; ++round) {
		const auto before = memory::free_frames();
		const auto again = qos::runtime::make_token();
		is_mapped = is_mapped && qos::runtime::map_shared_pages(FIRST, BIG, again) == SharedMapping::MAPPED
			&& qos::runtime::map_shared_pages(SECOND, BIG, again) == SharedMapping::MAPPED;
		const auto mapped = memory::free_frames();
		is_mapped = is_mapped && qos::runtime::unmap_pages(FIRST, BIG) && qos::runtime::unmap_pages(SECOND, BIG);
		const auto after = memory::free_frames();
		fewest_taken = before - mapped < fewest_taken ? before - mapped : fewest_taken;
		fewest_kept = before - after < fewest_kept ? before - after : fewest_kept;
	}
	check("a block's frames are taken once", is_mapped && fewest_taken == BIG);
	check("and all given back", fewest_kept == 0);
	qos::runtime::println("shmtest: {} failed (fewest frames taken {}, kept {})", failed, fewest_taken, fewest_kept);
	return static_cast<int>(failed);
}

} // namespace shmtest::detail

int main()
{
	const auto arguments = qos::runtime::arguments();
	if (arguments.size() == 3 && arguments[0] == "reader") {
		return shmtest::detail::reader(shmtest::detail::number_of(arguments[1]), shmtest::detail::number_of(arguments[2]));
	}
	return shmtest::detail::test();
}
