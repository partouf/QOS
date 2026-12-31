// The Linux system calls for memory (memory.h)
#include "memory.h"
#include "files.h"
#include "framebuffer.h"
#include "signatures.h"
#include "../compat/posix/shared_memory.h"
#include "threads.h"
#include "translation.h"

#include "qos/runtime/pages.h"
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"
#include "qos/runtime/system_call.h"
#include "qos/runtime/thread_storage.h"

#include <algorithm>
#include <bitset>
#include <optional>
#include <cerrno>
#include <cstring>
#include <sys/mman.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace linux_layer::memory::detail {

struct Range {
	std::uintptr_t start;
	std::uintptr_t end;
};
std::vector<Range> maps;	// what map() gave and unmap() didn't take back

// The rights set on taken pages other than WRITABLE, which they have when
// taken (set_rights; give_back_pages forgets them)
struct Rights {
	std::uintptr_t start;
	std::uintptr_t end;
	qos::syscall::Protection protection;
};
std::vector<Rights> rights;

bool may_write_code;	// set_may_write_code

constexpr std::uint32_t IN_PAGES = 1u << 31;	// map()'s own flag: not in the heap (no flag of Linux's)

// [start, end) gets protection in the record (WRITABLE: out of it)
void note_rights(const std::uintptr_t start, const std::uintptr_t end, const qos::syscall::Protection protection)
{
	std::vector<Rights> left;
	for (const auto &range : rights) {
		if (range.start < std::min(start, range.end)) {
			left.push_back({range.start, std::min(start, range.end), range.protection});
		}
		if (std::max(end, range.start) < range.end) {
			left.push_back({std::max(end, range.start), range.end, range.protection});
		}
	}
	if (protection != qos::syscall::Protection::WRITABLE) {
		left.push_back({start, end, protection});
	}
	rights = std::move(left);
}

// Whether none of [start, end) has rights other than WRITABLE recorded
bool is_writable(const std::uintptr_t start, const std::uintptr_t end)
{
	return std::ranges::none_of(rights, [start, end](const Rights &range) { return range.start < end && start < range.end; });
}

// Whether the rights wanted are no more than [start, end) has: what a
// change QKernel refuses (with threads: PROTECT_PAGES) may leave as it is
bool has_at_least(const std::uintptr_t start, const std::uintptr_t end, const qos::syscall::Protection wanted)
{
	if (wanted == qos::syscall::Protection::READ_ONLY) {
		return true;	// every page can be read
	}
	if (wanted == qos::syscall::Protection::WRITABLE && is_writable(start, end)) {
		return true;
	}
	auto at = start;
	while (at < end) {
		const auto in = std::ranges::find_if(rights, [at](const Rights &range) { return range.start <= at && at < range.end; });
		if (in == rights.end() || (in->protection != wanted && in->protection != qos::syscall::Protection::WRITABLE_CODE)) {
			return false;
		}
		at = in->end;
	}
	return true;
}

// Whether all of [start, end) is writable code
bool is_writable_code(const std::uintptr_t start, const std::uintptr_t end)
{
	auto at = start;
	while (at < end) {
		const auto in = std::ranges::find_if(rights, [at](const Rights &range) { return range.start <= at && at < range.end; });
		if (in == rights.end() || in->protection != qos::syscall::Protection::WRITABLE_CODE) {
			return false;
		}
		at = in->end;
	}
	return true;
}

// The rights of the page at address, as set_rights set them
qos::syscall::Protection rights_at(const std::uintptr_t address)
{
	const auto in = std::ranges::find_if(rights, [address](const Rights &range) {
		return range.start <= address && address < range.end;
	});
	return in != rights.end() ? in->protection : qos::syscall::Protection::WRITABLE;
}

// GS and the base behind it: the program's (set_thread_area's base, the
// GS it had when it last called), this layer's own (its thread-local
// storage) and the base set now. In 64-bit only the bases (FS's: QOS's and
// Linux's thread-local storage alike), set by SET_THREAD_BASE.
// (each thread's, in its record: threads.h)
void set_base(threads::Thread &thread, const std::uintptr_t base)
{
	if (thread.base_now != base) {
		qos::runtime::system_call(qos::syscall::SET_THREAD_BASE, base);
		thread.base_now = base;
	}
}

#if !defined(__x86_64__)
constexpr std::uint32_t USER_DATA = 0x2B;	// GS at a program's start

std::uint32_t read_gs()
{
	std::uint32_t gs;
	asm volatile("mov %0, gs" : "=r"(gs));
	return gs & 0xFFFF;
}

void load_gs(const std::uint32_t gs)
{
	asm volatile("mov gs, %0" : : "r"(gs) : "memory");
}
#endif

constexpr std::uintptr_t whole_pages(const std::uintptr_t length)
{
	return (length + qos::runtime::PAGE_SIZE - 1) & ~std::uintptr_t{qos::runtime::PAGE_SIZE - 1};
}


bool overlaps(const std::vector<Range> &ranges, const std::uintptr_t start, const std::uintptr_t end)
{
	return std::ranges::any_of(ranges, [start, end](const Range &range) { return range.start < end && start < range.end; });
}

void add(std::vector<Range> &ranges, const std::uintptr_t start, const std::uintptr_t end)
{
	const auto place = std::ranges::find_if(ranges, [start](const Range &range) { return range.start > start; });
	ranges.insert(place, {start, end});
}

// [start, end) out of ranges: what is left of one on either side stays
void remove(std::vector<Range> &ranges, const std::uintptr_t start, const std::uintptr_t end)
{
	std::vector<Range> left;
	for (const auto &range : ranges) {
		if (range.start < std::min(start, range.end)) {
			left.push_back({range.start, std::min(start, range.end)});
		}
		if (std::max(end, range.start) < range.end) {
			left.push_back({std::max(end, range.start), range.end});
		}
	}
	ranges = std::move(left);
}

// What map() gave that isn't the program's alone and anonymous: files (read
// into its pages), shared memory, the screen. advise() leaves them as they are
std::vector<Range> not_anonymous;

// [start, end) is no map any more
void forget(const std::uintptr_t start, const std::uintptr_t end)
{
	remove(maps, start, end);
	remove(not_anonymous, start, end);
}

// Pages QKernel didn't take back (UNMAP_PAGES with threads: no TLB
// shootdown), all writable: free for the program as if given back, zeroed
// when taken again (take_pages), so no frame goes anywhere while another
// core may still have the page in its TLB
std::vector<Range> high_kept;

// The pages below the heap taken for the Linux program, by number; and
// this layer's own there (its image: user.ld ends it with .bss, after which
// only the empty .ctors comes)
std::bitset<PAGES_END / qos::runtime::PAGE_SIZE> taken;
// and those placed for libposix's shared memory (memfd_create's maps): not
// the program's, which give_back_pages never touches
std::bitset<PAGES_END / qos::runtime::PAGE_SIZE> placed;
std::bitset<PAGES_END / qos::runtime::PAGE_SIZE> kept;	// as high_kept below the heap
extern "C" char __code_start[];
extern "C" char __ctors_end[];
constexpr std::uintptr_t LOWEST = 0x400000;	// what free_pages hands out below the heap starts here

#if defined(__x86_64__)
// Above 4GB the same as sorted lists of ranges (a bitmap of that much would
// be too large): the program's pages, and libposix's shared memory placed
// there
std::vector<Range> high_taken;
std::vector<Range> high_placed;
// Address space reserved without memory (mmap PROT_NONE, anonymous): no
// pages until mprotect gives part of it access (take_missing), as Chrome's
// allocators reserve tens of GB up front
std::vector<Range> high_reserved;

bool is_high(const std::uintptr_t address)
{
	return address >= HIGH_START && address < HIGH_END;	// not this layer's own, far above
}

// The first free place of bytes above 4GB, 0 if none
std::uintptr_t free_high(const std::uintptr_t bytes)
{
	auto candidate = HIGH_START;
	for (;;) {
		const auto end = candidate + bytes;
		if (end > HIGH_END || end < candidate) {
			return 0;
		}
		std::uintptr_t past = 0;	// the end of what is in the way, 0 if nothing is
		for (const auto *ranges : {&high_taken, &high_placed, &high_reserved}) {
			for (const auto &range : *ranges) {
				if (range.start < end && candidate < range.end) {
					past = std::max(past, range.end);
				}
			}
		}
		if (past == 0) {
			return candidate;
		}
		candidate = past;
	}
}
// The start of kept pages (high_kept, ranges one after another counting
// as one) with room for bytes; 0 if there is none. Not those inside a
// reservation made over them since: they are its own.
std::uintptr_t kept_run(const std::uintptr_t bytes)
{
	auto free = high_kept;
	for (const auto &range : high_reserved) {
		remove(free, range.start, range.end);
	}
	std::uintptr_t run_start = 0;
	std::uintptr_t run_end = 0;
	for (const auto &range : free) {	// sorted by start (add)
		if (range.start != run_end) {
			run_start = range.start;
		}
		run_end = range.end;
		if (run_end - run_start >= bytes) {
			return run_start;
		}
	}
	return 0;
}

// Whether [start, end) lies inside reservations
bool is_reserved(const std::uintptr_t start, const std::uintptr_t end)
{
	auto at = start;
	while (at < end) {
		const auto found = std::ranges::find_if(high_reserved, [at](const Range &range) { return range.start <= at && at < range.end; });
		if (found == high_reserved.end()) {
			return false;
		}
		at = found->end;
	}
	return true;
}
#else
bool is_high(const std::uintptr_t)
{
	return false;
}
#endif

bool is_own(const std::uintptr_t page)
{
	return page >= (reinterpret_cast<std::uintptr_t>(__code_start) & ~std::uintptr_t{qos::runtime::PAGE_SIZE - 1})
		&& page < whole_pages(reinterpret_cast<std::uintptr_t>(__ctors_end));
}

// Whether [start, end), pages, lie in the page area with nothing there:
// no pages taken or placed, no reservation, none of this layer's own
bool is_free(const std::uintptr_t start, const std::uintptr_t end)
{
	if (!is_page_area(start, end - start)) {
		return false;
	}
#if defined(__x86_64__)
	if (is_high(start)) {
		return !overlaps(high_taken, start, end) && !overlaps(high_placed, start, end) && !overlaps(high_reserved, start, end);
	}
#endif
	for (auto page = start; page < end; page += qos::runtime::PAGE_SIZE) {
		const auto index = page / qos::runtime::PAGE_SIZE;
		if (taken[index] || placed[index] || is_own(page)) {
			return false;
		}
	}
	return true;
}

// Whether all of [start, end), pages, are taken (a mapping in the page area)
bool is_taken(const std::uintptr_t start, const std::uintptr_t end)
{
#if defined(__x86_64__)
	if (is_high(start)) {
		auto at = start;
		while (at < end) {
			const auto in = std::ranges::find_if(high_taken, [at](const Range &range) { return range.start <= at && at < range.end; });
			if (in == high_taken.end()) {
				return false;
			}
			at = in->end;
		}
		return true;
	}
#endif
	for (auto page = start; page < end; page += qos::runtime::PAGE_SIZE) {
		if (page >= PAGES_END || !taken[page / qos::runtime::PAGE_SIZE]) {
			return false;
		}
	}
	return true;
}

// function(first page's address, count) for each run of taken pages in
// [start, end)
template <typename Function>
void for_taken(const std::uintptr_t start, const std::uintptr_t end, const Function function)
{
	const auto last = std::min(end, PAGES_END) / qos::runtime::PAGE_SIZE;
	for (auto page = start / qos::runtime::PAGE_SIZE; page < last;) {
		if (!taken[page]) {
			++page;
			continue;
		}
		const auto first = page;
		while (page < last && taken[page]) {
			++page;
		}
		function(first * qos::runtime::PAGE_SIZE, static_cast<std::uint32_t>(page - first));
	}
}

// The parts of [start, end) that are the program's own anonymous memory
std::vector<Range> anonymous_in(const std::uintptr_t start, const std::uintptr_t end)
{
	std::vector<Range> found;
	const auto take = [&found, start, end](const Range &range) {
		if (std::max(start, range.start) < std::min(end, range.end)) {
			found.push_back({std::max(start, range.start), std::min(end, range.end)});
		}
	};
	std::ranges::for_each(maps, take);
#if defined(__x86_64__)
	std::ranges::for_each(high_taken, take);
#endif
	for_taken(start, end, [&take](const std::uintptr_t first, const std::uint32_t pages) {
		take({first, first + std::uintptr_t{pages} * qos::runtime::PAGE_SIZE});
	});
	for (const auto &range : not_anonymous) {
		remove(found, range.start, range.end);
	}
	return found;
}

// Zeroes, pages that can't be written too (their rights changed for it);
// false if some couldn't be (with threads: no TLB shootdown)
bool clear(const Range &range)
{
	using Protection = qos::syscall::Protection;
	constexpr auto PAGE = qos::runtime::PAGE_SIZE;
	if (is_writable(range.start, range.end) || is_writable_code(range.start, range.end)) {
		memset(reinterpret_cast<void *>(range.start), 0, range.end - range.start);
		return true;
	}
	bool is_done = true;
	for (auto page = range.start; page < range.end; page += PAGE) {
		const auto protection = rights_at(page);
		const bool can_write = protection == Protection::WRITABLE || protection == Protection::WRITABLE_CODE;
		if (!can_write && !set_rights(page, 1, Protection::WRITABLE)) {
			is_done = false;
			continue;
		}
		memset(reinterpret_cast<void *>(page), 0, PAGE);
		is_done = (can_write || set_rights(page, 1, protection)) && is_done;
	}
	return is_done;
}

qos::syscall::Protection protection_of(const std::uint32_t protection)
{
	return (protection & PROT_EXEC) != 0 ? qos::syscall::Protection::EXECUTABLE
		: (protection & PROT_WRITE) != 0 ? qos::syscall::Protection::WRITABLE : qos::syscall::Protection::READ_ONLY;
}

// length bytes of the file at offset in it to into, zeroed pages (the file
// may end before: the rest stays 0); 0 or minus the error. In a program
// that may write code only a signed file's, as they were signed: a library
// of nothing but data can lead the signed code astray (the loader's
// relocations and constructors), and what is in an unsigned file can change
// between a look at it and its use.
std::int32_t read_file(const std::int32_t descriptor, const std::uint64_t offset, const std::uintptr_t into,
	const std::uintptr_t length)
{
	auto *const bytes = reinterpret_cast<char *>(into);
	if (may_write_code) {
		if (const auto file = signatures::SignedFile::open(descriptor)) {
			const auto there = offset < file->size() ? std::min<std::uint64_t>(length, file->size() - offset) : 0;
			return file->read(offset, {bytes, there}) ? 0 : -EACCES;
		}
		qos::runtime::println(qos::runtime::stream::err(), "linux: {}: not signed: not mapped in a program with a JIT",
			files::path_behind(descriptor));
		return -EACCES;
	}
	for (std::uintptr_t done = 0; done < length;) {
		const auto read = pread(descriptor, bytes + done, length - done, static_cast<off_t>(offset + done));
		if (read < 0) {
			return -translation::linux_error(errno);
		}
		if (read == 0) {
			break;
		}
		done += static_cast<std::uintptr_t>(read);
	}
	return 0;
}

// A mapping in the pages below the heap: at address (MAP_FIXED) or where
// there is room, length bytes of the file at offset in it (descriptor -1:
// none), with protection
std::intptr_t map_pages(const std::uintptr_t address, const std::uintptr_t length, const std::uint32_t protection,
	const std::uint32_t flags, const std::int32_t descriptor, const std::uint64_t offset)
{
	constexpr std::uint32_t FIXED_NOREPLACE = 0x100000;	// MAP_FIXED_NOREPLACE
	const auto bytes = whole_pages(length);
	if (bytes < length || bytes / qos::runtime::PAGE_SIZE > UINT32_MAX) {	// MAP_PAGES counts in 32 bits
		return -ENOMEM;
	}
	const auto count = static_cast<std::uint32_t>(bytes / qos::runtime::PAGE_SIZE);
	const bool is_fixed = (flags & (MAP_FIXED | FIXED_NOREPLACE)) != 0;
	auto start = address;
	if (is_fixed) {
		if (address % qos::runtime::PAGE_SIZE != 0 || !is_page_area(address, bytes)) {
			return -EINVAL;
		}
#if defined(__x86_64__)
		if (is_high(address) && (flags & FIXED_NOREPLACE) != 0 && overlaps(high_taken, address, address + bytes)) {
			return -EEXIST;
		}
#endif
		for (auto page = address; !is_high(address) && page < address + bytes; page += qos::runtime::PAGE_SIZE) {
			if (is_own(page) || ((flags & FIXED_NOREPLACE) != 0 && taken[page / qos::runtime::PAGE_SIZE])) {
				return (flags & FIXED_NOREPLACE) != 0 ? -EEXIST : -ENOMEM;
			}
		}
		if (is_writable_code(address, address + bytes)) {	// V8 puts its builtins into its code range: it stays that
			memset(reinterpret_cast<void *>(address), 0, bytes);
			remove(not_anonymous, address, address + bytes);
			if (descriptor != -1) {
				note_not_anonymous(address, length);
			}
			const auto error = descriptor != -1 ? read_file(descriptor, offset, address, length) : 0;
			return error != 0 ? error : static_cast<std::intptr_t>(address);
		}
		give_back_pages(address, count);
		forget(address, address + bytes);
	} else {
		start = free_pages(count);
		if (start == 0) {
			return -ENOMEM;
		}
	}
	if (!take_pages(start, count)) {
		return -ENOMEM;
	}
	if (descriptor != -1) {
		if (const auto error = read_file(descriptor, offset, start, length); error != 0) {
			give_back_pages(start, count);
			return error;
		}
	}
	// (refused, with threads: read only is left writable, as protect does;
	// executable can't be)
	if (protection_of(protection) != qos::syscall::Protection::WRITABLE
		&& !set_rights(start, count, protection_of(protection))
		&& protection_of(protection) != qos::syscall::Protection::READ_ONLY
		&& !(may_write_code && set_rights(start, count, qos::syscall::Protection::WRITABLE_CODE))) {	// a library, with threads
		give_back_pages(start, count);
		return -EACCES;
	}
	if (descriptor != -1 || (flags & MAP_SHARED) != 0) {
		note_not_anonymous(start, length);
	}
	return static_cast<std::intptr_t>(start);
}

#if defined(__x86_64__)
// The pages of [start, end) not taken yet: taken now (zeroed, writable);
// false if memory runs out (what was taken here stays, as on Linux a
// partial commit). had_some: whether some were taken before.
bool take_missing(const std::uintptr_t start, const std::uintptr_t end, bool &had_some)
{
	had_some = false;
	auto at = start;
	while (at < end) {
		const auto in = std::ranges::find_if(high_taken, [at](const Range &range) { return range.start <= at && at < range.end; });
		if (in != high_taken.end()) {
			had_some = true;
			at = std::min(in->end, end);
			continue;
		}
		auto gap_end = end;
		for (const auto &range : high_taken) {
			if (range.start > at && range.start < gap_end) {
				gap_end = range.start;
			}
		}
		if (!take_pages(at, static_cast<std::uint32_t>((gap_end - at) / qos::runtime::PAGE_SIZE))) {
			return false;
		}
		at = gap_end;
	}
	return true;
}

// Writable and executable (mprotect): taken pages, or a reservation, whose
// missing pages QKernel supplies when they are touched; they count as taken
std::int32_t make_writable_code(const std::uintptr_t start, const std::uintptr_t length)
{
	const auto end = start + whole_pages(length);
	if (!may_write_code || !is_high(start) || start % qos::runtime::PAGE_SIZE != 0
		|| (!is_reserved(start, end) && !is_taken(start, end))
		|| !set_rights(start, static_cast<std::uint32_t>((end - start) / qos::runtime::PAGE_SIZE),
			qos::syscall::Protection::WRITABLE_CODE)) {
		return -EACCES;
	}
	remove(high_taken, start, end);
	add(high_taken, start, end);
	return 0;
}

// PROT_NONE on a reservation's pages: those it has made read only (what is
// in them kept). With threads QKernel changes no rights (no TLB
// shootdown): then they stay as they are.
std::int32_t protect_taken(const std::uintptr_t start, const std::uintptr_t end)
{
	for (const auto &range : high_taken) {
		const auto first = std::max(start, range.start);
		const auto last = std::min(end, range.end);
		if (first < last) {
			static_cast<void>(set_rights(first, static_cast<std::uint32_t>((last - first) / qos::runtime::PAGE_SIZE),
				qos::syscall::Protection::READ_ONLY));
		}
	}
	return 0;
}
#endif

} // namespace linux_layer::memory::detail

namespace linux_layer::memory {

bool is_page_area(const std::uintptr_t start, const std::uint64_t bytes)
{
	const auto is_in = [start, bytes](const std::uintptr_t first, const std::uintptr_t end) {
		return start >= first && start <= end && bytes <= end - start;
	};
#if defined(__x86_64__)
	return is_in(0, PAGES_END) || is_in(HIGH_START, HIGH_END);
#else
	return is_in(0, PAGES_END);
#endif
}

bool take_pages(const std::uintptr_t start, const std::uint32_t count)
{
	const auto bytes = std::uintptr_t{count} * qos::runtime::PAGE_SIZE;
	if (!is_page_area(start, bytes)) {
		return false;
	}
	constexpr auto PAGE = qos::runtime::PAGE_SIZE;
	const auto end = start + bytes;
	// kept pages again (zeroed), the others new from QKernel
	const auto take = [](const std::uintptr_t first, const std::uintptr_t last, const bool is_kept) {
		if (is_kept) {
			memset(reinterpret_cast<void *>(first), 0, last - first);
			return true;
		}
		return qos::runtime::map_pages(first, static_cast<std::uint32_t>((last - first) / PAGE));
	};
#if defined(__x86_64__)
	if (detail::is_high(start)) {
		if (detail::overlaps(detail::high_taken, start, end) || detail::overlaps(detail::high_placed, start, end)) {
			return false;
		}
		for (auto at = start; at < end;) {
			const auto in = std::ranges::find_if(detail::high_kept, [at](const detail::Range &range) {
				return range.start <= at && at < range.end;
			});
			auto last = end;
			if (in != detail::high_kept.end()) {
				last = std::min(in->end, end);
			} else {
				for (const auto &range : detail::high_kept) {
					if (range.start > at && range.start < last) {
						last = range.start;
					}
				}
			}
			if (!take(at, last, in != detail::high_kept.end())) {
				return false;
			}
			detail::remove(detail::high_kept, at, last);
			detail::add(detail::high_taken, at, last);
			at = last;
		}
		return true;
	}
#endif
	for (auto at = start; at < end;) {
		const bool is_kept = detail::kept[at / PAGE];
		auto last = at + PAGE;
		while (last < end && detail::kept[last / PAGE] == is_kept) {
			last += PAGE;
		}
		if (!take(at, last, is_kept)) {
			return false;
		}
		for (auto page = at; page < last; page += PAGE) {
			detail::kept.reset(page / PAGE);
			detail::taken.set(page / PAGE);
		}
		at = last;
	}
	return true;
}

std::uintptr_t free_pages(const std::uint32_t count)
{
#if defined(__x86_64__)
	if (const auto high = detail::free_high(std::uintptr_t{count} * qos::runtime::PAGE_SIZE); high != 0) {
		return high;
	}
#endif
	std::uint32_t run = 0;
	for (auto page = detail::LOWEST / qos::runtime::PAGE_SIZE; page < PAGES_END / qos::runtime::PAGE_SIZE; ++page) {
		const bool is_free = !detail::taken[page] && !detail::placed[page] && !detail::is_own(page * qos::runtime::PAGE_SIZE);
		run = is_free ? run + 1 : 0;
		if (run == count) {
			return (page + 1 - count) * qos::runtime::PAGE_SIZE;
		}
	}
	return 0;
}

void set_may_write_code(const bool may) { detail::may_write_code = may; }

void place_shared_memory()
{
	qos::posix::shared_memory::set_placement(
		[](const std::uint32_t count) {
			const auto start = free_pages(count);
#if defined(__x86_64__)
			if (detail::is_high(start)) {
				detail::add(detail::high_placed, start, start + std::uintptr_t{count} * qos::runtime::PAGE_SIZE);
				return start;
			}
#endif
			for (std::uint32_t i = 0; start != 0 && i < count; ++i) {
				detail::placed.set(start / qos::runtime::PAGE_SIZE + i);
			}
			return start;
		},
		[](const std::uintptr_t start, const std::uint32_t count) {
#if defined(__x86_64__)
			if (detail::is_high(start)) {
				detail::remove(detail::high_placed, start, start + std::uintptr_t{count} * qos::runtime::PAGE_SIZE);
				return;
			}
#endif
			for (std::uint32_t i = 0; i < count; ++i) {
				detail::placed.reset(start / qos::runtime::PAGE_SIZE + i);
			}
		});
}

bool set_rights(const std::uintptr_t start, const std::uint32_t count, const qos::syscall::Protection protection)
{
	if (!qos::runtime::protect_pages(start, count, protection)) {
		return false;
	}
	detail::note_rights(start, start + std::uintptr_t{count} * qos::runtime::PAGE_SIZE, protection);
	return true;
}

void give_back_pages(const std::uintptr_t start, const std::uint32_t count)
{
	// QKernel takes them back, or (with threads) refuses: then writable ones
	// are kept (detail::kept), others stay as they are
	const auto give_back = [](const std::uintptr_t first, const std::uintptr_t last) {
		if (qos::runtime::unmap_pages(first, static_cast<std::uint32_t>((last - first) / qos::runtime::PAGE_SIZE))) {
			detail::note_rights(first, last, qos::syscall::Protection::WRITABLE);
			return true;
		}
		return false;
	};
#if defined(__x86_64__)
	if (detail::is_high(start)) {
		const auto end = start + std::uintptr_t{count} * qos::runtime::PAGE_SIZE;
		const auto taken = detail::high_taken;	// a copy: removed from while walked
		for (const auto &range : taken) {
			const auto first = std::max(start, range.start);
			const auto last = std::min(end, range.end);
			if (first >= last) {
				continue;
			}
			if (give_back(first, last)) {
				detail::remove(detail::high_taken, first, last);
			} else if (detail::is_writable(first, last)) {
				detail::remove(detail::high_taken, first, last);
				detail::add(detail::high_kept, first, last);
			}
		}
		return;
	}
#endif
	detail::for_taken(start, start + std::uintptr_t{count} * qos::runtime::PAGE_SIZE,
		[&give_back](const std::uintptr_t first, const std::uint32_t pages) {
			const auto last = first + std::uintptr_t{pages} * qos::runtime::PAGE_SIZE;
			const bool is_given = give_back(first, last);
			if (!is_given && !detail::is_writable(first, last)) {
				return;
			}
			for (std::uint32_t i = 0; i < pages; ++i) {
				detail::taken.reset(first / qos::runtime::PAGE_SIZE + i);
				detail::kept.set(first / qos::runtime::PAGE_SIZE + i, !is_given);
			}
		});
}

void give_back_all()
{
	// not the stack this runs on: an execve in a copy that a thread made
	// (fork from Node's loader thread, tsx starting esbuild) runs on that
	// thread's stack, pages of the program's. A window around this frame
	// stays (the calls above it, and those below it until the new program
	// starts on this layer's own stack), as the program's until it ends
	constexpr auto PAGE = qos::runtime::PAGE_SIZE;
	constexpr std::uintptr_t KEPT_AROUND = 128 * 1024;
	const auto in_use = reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0)) / PAGE * PAGE;
	const auto kept_start = in_use > KEPT_AROUND ? in_use - KEPT_AROUND : 0;
	const auto kept_end = in_use + PAGE + KEPT_AROUND;
	const auto give_back_outside_kept = [&](const std::uintptr_t start, const std::uintptr_t end) {
		const auto before_end = end < kept_start ? end : kept_start;
		if (start < before_end) {
			give_back_pages(start, static_cast<std::uint32_t>((before_end - start) / PAGE));
		}
		const auto after_start = start > kept_end ? start : kept_end;
		if (after_start < end) {
			give_back_pages(after_start, static_cast<std::uint32_t>((end - after_start) / PAGE));
		}
	};
	give_back_outside_kept(0, PAGES_END);
#if defined(__x86_64__)
	const auto taken = detail::high_taken;
	for (const auto &range : taken) {
		give_back_outside_kept(range.start, range.end);
	}
#endif
}

std::intptr_t map(const std::uintptr_t address, const std::uintptr_t length, const std::uint32_t protection,
	const std::uint32_t flags, const std::int32_t descriptor, const std::uint64_t offset)
{
	constexpr std::uint32_t FIXED_NOREPLACE = 0x100000;	// MAP_FIXED_NOREPLACE
	if (length == 0) {
		return -EINVAL;
	}
	if ((protection & PROT_WRITE) != 0 && (protection & PROT_EXEC) != 0) {
#if defined(__x86_64__)
		if (detail::may_write_code && (flags & MAP_ANONYMOUS) != 0) {
			const auto start = map(address, length, PROT_READ | PROT_WRITE, flags | detail::IN_PAGES, descriptor, offset);
			if (start < 0 && start > -4096) {
				return start;
			}
			const auto error = detail::make_writable_code(static_cast<std::uintptr_t>(start), length);
			if (error != 0) {
				static_cast<void>(unmap(static_cast<std::uintptr_t>(start), length));
			}
			return error != 0 ? error : start;
		}
#endif
		return -EACCES;
	}
	const auto screen = (flags & MAP_ANONYMOUS) == 0 ? files::framebuffer_of(descriptor) : std::nullopt;
	if (screen) {
		const auto address = framebuffer::map(*screen, length);
		if (address < 0 && address > -4096) {
			return address;
		}
		const auto start = static_cast<std::uintptr_t>(address);
		if (!std::ranges::contains(detail::maps, start, &detail::Range::start)) {	// else mapped already
			detail::maps.push_back({start, start + detail::whole_pages(length)});
			note_not_anonymous(start, length);
		}
		return address;
	}
	const bool is_file = (flags & MAP_ANONYMOUS) == 0;
	if (is_file && files::is_memory(descriptor)) {
		if (detail::may_write_code && (flags & MAP_SHARED) == 0) {	// a private copy, as a library is mapped
			return -EACCES;
		}
		void *memory = mmap(nullptr, length, static_cast<int>(protection), static_cast<int>(flags), descriptor,
			static_cast<off_t>(offset));
		return memory != MAP_FAILED ? static_cast<std::intptr_t>(reinterpret_cast<std::uintptr_t>(memory))
			: -translation::linux_error(errno);
	}
	if (is_file && (flags & MAP_SHARED) != 0 && (protection & PROT_WRITE) != 0) {
		return -ENODEV;	// written back to the file: not on QOS
	}
	// an address asked for without MAP_FIXED (a hint) is taken where it is
	// free, as Linux takes it (JavaScriptCore's heap: at a place of its own)
	const bool is_hint_free = !is_file && address != 0 && (flags & (MAP_FIXED | FIXED_NOREPLACE)) == 0
		&& address % qos::runtime::PAGE_SIZE == 0 && detail::is_free(address, address + detail::whole_pages(length));
#if defined(__x86_64__)
	if (!is_file && (protection & (PROT_READ | PROT_WRITE | PROT_EXEC)) == 0 && (flags & (MAP_FIXED | FIXED_NOREPLACE)) == 0) {
		// a reservation: address space only
		const auto bytes = detail::whole_pages(length);
		const auto start = is_hint_free ? address : detail::free_high(bytes);
		if (start == 0) {
			return -ENOMEM;
		}
		detail::add(detail::high_reserved, start, start + bytes);
		return static_cast<std::intptr_t>(start);
	}
#endif
	if (is_file || (flags & (MAP_FIXED | FIXED_NOREPLACE | detail::IN_PAGES)) != 0 || (protection & PROT_EXEC) != 0) {
		return detail::map_pages(address, length, protection, flags, is_file ? descriptor : -1, offset);
	}
#if defined(__x86_64__)
	// pages kept from earlier unmaps (with threads QKernel takes none back)
	// first, wherever the hint was: else each new map with a hint of its own
	// (V8's are at random) takes new pages and the kept ones are never used
	// again (npm grew to 1.4GB with V8 holding 30MB, 2026-12-24)
	if (const auto reused = detail::kept_run(detail::whole_pages(length)); reused != 0) {
		return detail::map_pages(reused, length, protection, flags | FIXED_NOREPLACE, -1, 0);
	}
#endif
	if (is_hint_free) {
		return detail::map_pages(address, length, protection, flags | FIXED_NOREPLACE, -1, 0);
	}
#if defined(__x86_64__)
	// Pages of its own, not libposix's mmap: that is the heap, which never
	// gives any back to QOS (a copy kept all of it through its execve)
	constexpr std::uint32_t BELOW_4GB = 0x40;	// MAP_32BIT
	if ((flags & (MAP_SHARED | BELOW_4GB)) == 0) {
		return detail::map_pages(0, length, protection, flags, -1, 0);
	}
#endif
	// Linux's flags have the values of QOS's C library
	void *memory = mmap(nullptr, length, static_cast<int>(protection), static_cast<int>(flags), -1, 0);
	if (memory == MAP_FAILED) {
		return -translation::linux_error(errno);
	}
	const auto start = reinterpret_cast<std::uintptr_t>(memory);
	detail::maps.push_back({start, start + detail::whole_pages(length)});
	if ((flags & MAP_SHARED) != 0) {
		note_not_anonymous(start, length);
	}
	return static_cast<std::intptr_t>(start);
}

void note_not_anonymous(const std::uintptr_t start, const std::uintptr_t length)
{
	detail::not_anonymous.push_back({start, start + detail::whole_pages(length)});
}

std::int32_t unmap(const std::uintptr_t address, const std::uintptr_t length)
{
	if (framebuffer::is_kept(address)) {
		return 0;
	}
	if (address < PAGES_END || detail::is_high(address)) {
		// libposix's shared memory, if it is one; not its munmap, which says
		// 0 for any address it doesn't know (as POSIX lets it), so the pages
		// below were never given back once libposix had a map of its own:
		// npm held some 500MB that V8 had unmapped (2026-12-24)
		if (qos::posix::shared_memory::unmap(address)) {
			return 0;
		}
		if (address % qos::runtime::PAGE_SIZE != 0) {
			return -EINVAL;
		}
		give_back_pages(address, static_cast<std::uint32_t>(detail::whole_pages(length) / qos::runtime::PAGE_SIZE));
		detail::forget(address, address + detail::whole_pages(length));
#if defined(__x86_64__)
		detail::remove(detail::high_reserved, address, address + detail::whole_pages(length));
#endif
		return 0;
	}
	const auto result = translation::result_of(munmap(reinterpret_cast<void *>(address), length));
	if (result == 0) {
		detail::forget(address, address + detail::whole_pages(length));
	}
	return result;
}

std::int32_t residence(const std::uintptr_t address, const std::uintptr_t length, unsigned char *const into)
{
#if defined(__x86_64__)
	constexpr std::uintptr_t LOWEST_MAPPED = 0x10000;	// qos/kernel/paging.h's USER_START
#else
	constexpr std::uintptr_t LOWEST_MAPPED = 0x400000;
#endif
	constexpr auto PAGE = qos::runtime::PAGE_SIZE;
	if (address % PAGE != 0) {
		return -EINVAL;
	}
	const auto end = address + detail::whole_pages(length);
	if (end < address) {
		return -ENOMEM;
	}
	for (auto page = address; page < end; page += PAGE) {
		const bool is_placed = page < PAGES_END || detail::is_high(page);
		const bool is_in_heap = std::ranges::any_of(detail::maps, [page](const detail::Range &range) {
			return range.start <= page && page < range.end;
		});
		bool is_there = true;
		if (page < LOWEST_MAPPED) {
			return -ENOMEM;
		}
		if (is_placed && !is_in_heap && !detail::is_taken(page, page + PAGE)) {
#if defined(__x86_64__)
			if (!detail::is_reserved(page, page + PAGE)) {
				return -ENOMEM;
			}
			is_there = false;	// reserved, no memory yet
#else
			return -ENOMEM;
#endif
		}
		into[(page - address) / PAGE] = is_there ? 1 : 0;
	}
	return 0;
}

std::intptr_t remap(const std::uintptr_t address, const std::uintptr_t old_length, const std::uintptr_t new_length,
	const std::uint32_t flags, const std::uintptr_t new_address)
{
	constexpr std::uint32_t MAY_MOVE = 1;		// MREMAP_MAYMOVE
	constexpr std::uint32_t FIXED = 2;		// MREMAP_FIXED
	constexpr std::uint32_t DONT_UNMAP = 4;		// MREMAP_DONTUNMAP
	constexpr auto PAGE = qos::runtime::PAGE_SIZE;
	const auto old_bytes = detail::whole_pages(old_length);
	const auto new_bytes = detail::whole_pages(new_length);
	const bool may_move = (flags & MAY_MOVE) != 0;
	const bool is_fixed = (flags & FIXED) != 0;
	const bool keeps_old = (flags & DONT_UNMAP) != 0;
	if (address % PAGE != 0 || new_bytes == 0 || (flags & ~(MAY_MOVE | FIXED | DONT_UNMAP)) != 0
		|| ((is_fixed || keeps_old) && !may_move) || (keeps_old && old_bytes != new_bytes)
		|| (is_fixed && (new_address % PAGE != 0 || (new_address < address + old_bytes && address < new_address + new_bytes)))) {
		return -EINVAL;
	}
	const bool is_placed_range = address < PAGES_END || detail::is_high(address);
	if (is_placed_range ? !detail::is_taken(address, address + old_bytes)
			    : !std::ranges::any_of(detail::maps, [address, old_bytes](const detail::Range &range) {
				      return range.start <= address && address + old_bytes <= range.end;
			      })) {
		return -EFAULT;	// no mapping there (or not all of it)
	}
	if (!is_fixed && !keeps_old && new_bytes <= old_bytes) {	// in place
		if (new_bytes < old_bytes) {
			if (const auto result = unmap(address + new_bytes, old_bytes - new_bytes); result != 0) {
				return result;
			}
		}
		return static_cast<std::intptr_t>(address);
	}
	if (!may_move) {
		return -ENOMEM;
	}
	// new pages: at new_address, or beside the old ones' kind (the pages
	// this layer places, or the heap's)
	const bool is_placed = is_placed_range;
	const auto count = static_cast<std::uint32_t>(new_bytes / PAGE);
	std::uintptr_t target = 0;
	if (is_fixed || is_placed) {
		if (is_fixed) {
			if (!is_page_area(new_address, new_bytes)) {
				return -EINVAL;
			}
			static_cast<void>(unmap(new_address, new_bytes));	// what was there goes, a reservation too
			target = new_address;
		} else {
			target = free_pages(count);
		}
		if (target == 0 || !take_pages(target, count)) {
			return -ENOMEM;
		}
	} else {
		void *memory = mmap(nullptr, new_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (memory == MAP_FAILED) {
			return -translation::linux_error(errno);
		}
		target = reinterpret_cast<std::uintptr_t>(memory);
		detail::maps.push_back({target, target + new_bytes});
	}
	memcpy(reinterpret_cast<void *>(target), reinterpret_cast<const void *>(address), std::min(old_bytes, new_bytes));
	// the old pages' rights (their first page's), where they can be set
	const auto protection = is_placed ? detail::rights_at(address) : qos::syscall::Protection::WRITABLE;
	if (protection != qos::syscall::Protection::WRITABLE && (is_fixed || is_placed) && !set_rights(target, count, protection)) {
		static_cast<void>(unmap(target, new_bytes));
		return -EACCES;
	}
	if (detail::overlaps(detail::not_anonymous, address, address + std::max<std::uintptr_t>(old_bytes, PAGE))) {
		note_not_anonymous(target, new_bytes);
	}
	if (!keeps_old) {
		static_cast<void>(unmap(address, old_bytes));
	}
	return static_cast<std::intptr_t>(target);
}

std::int32_t advise(const std::uintptr_t address, const std::uintptr_t length, const std::uint32_t advice)
{
	constexpr std::uint32_t DONT_NEED = 4;		// MADV_DONTNEED
	constexpr std::uint32_t DONT_NEED_LOCKED = 24;	// MADV_DONTNEED_LOCKED
	if (advice != DONT_NEED && advice != DONT_NEED_LOCKED) {
		return 0;
	}
	const auto end = address + detail::whole_pages(length);
	if (address % qos::runtime::PAGE_SIZE != 0 || end < address) {
		return -EINVAL;
	}
	bool is_done = true;
	for (const auto &range : detail::anonymous_in(address, end)) {
		is_done = detail::clear(range) && is_done;
	}
	return is_done ? 0 : -EINVAL;
}

void unmap_all()
{
	framebuffer::forget_all();
	for (const auto &range : detail::maps) {
		if (range.start >= PAGES_END && !detail::is_high(range.start)) {
			munmap(reinterpret_cast<void *>(range.start), range.end - range.start);
		}
	}
	detail::maps.clear();
	detail::not_anonymous.clear();
	give_back_all();
#if defined(__x86_64__)
	detail::high_reserved.clear();
#endif
}

std::int32_t protect(const std::uintptr_t address, const std::uintptr_t length, const std::uint32_t protection)
{
	if ((protection & PROT_WRITE) != 0 && (protection & PROT_EXEC) != 0) {
#if defined(__x86_64__)
		return detail::make_writable_code(address, length);
#else
		return -EACCES;
#endif
	}
	if (address >= PAGES_END && !detail::is_high(address)) {
		// the heap's (libposix's mmap): always readable and writable, which
		// QKernel doesn't change; glibc asks for its threads' stacks (their
		// guard pages: not kept)
		return (protection & PROT_EXEC) != 0 ? -EACCES : 0;
	}
	const auto wanted = detail::protection_of(protection);
	const auto pages = length / qos::runtime::PAGE_SIZE + (length % qos::runtime::PAGE_SIZE != 0 ? 1 : 0);
#if defined(__x86_64__)
	const auto end = address + std::uintptr_t{pages} * qos::runtime::PAGE_SIZE;
	if (length != 0 && detail::is_reserved(address, end)) {
		// access given to a reservation's pages: those it has no pages for
		// yet get new ones (writable: MAP_PAGES alone, also with threads);
		// PROT_NONE takes access back from those it has (read only: QOS has
		// no pages without), keeping what is in them, as Linux does
		if ((protection & (PROT_READ | PROT_WRITE | PROT_EXEC)) == 0) {
			return detail::protect_taken(address, end);
		}
		bool had_some = false;
		if (!detail::take_missing(address, end, had_some)) {
			return -ENOMEM;
		}
		if (wanted == qos::syscall::Protection::WRITABLE && !had_some) {
			return 0;	// all new: writable already
		}
	}
#endif
	if (length == 0) {
		return 0;
	}
	if (address < PAGES_END || detail::is_high(address)) {
		if (set_rights(address, pages, wanted)) {	// kept for remap
			return 0;
		}
		// refused (with threads: no TLB shootdown): no more rights than the
		// pages have is left as it is, as if done (the program's own
		// protection, of its own memory); more (executable) can't be
		const auto end = address + std::uintptr_t{pages} * qos::runtime::PAGE_SIZE;
		return detail::has_at_least(address, end, wanted) ? 0 : -EACCES;
	}
	return qos::runtime::protect_pages(address, pages, wanted) ? 0 : -EACCES;
}

#if defined(__x86_64__)
std::int32_t control_thread_base(const std::uint32_t code, const std::uintptr_t address)
{
	constexpr std::uint32_t SET_FS = 0x1002;
	constexpr std::uint32_t GET_FS = 0x1003;
	switch (code) {
	case SET_FS:
		threads::current().program_base = address;	// from the system call's end on
		return 0;
	case GET_FS:
		*reinterpret_cast<std::uintptr_t *>(address) = threads::current().program_base;
		return 0;
	default:
		return -EINVAL;
	}
}

void enter_own()
{
	auto &thread = threads::current();
	detail::set_base(thread, thread.own_base);
}

void leave_to_program()
{
	auto &thread = threads::current();
	detail::set_base(thread, thread.program_base);
}

void forget_thread_area()
{
	auto &thread = threads::current();
	thread.own_base = qos::runtime::thread_storage::current();
	thread.base_now = thread.own_base;
	thread.program_base = 0;
}
#else
std::int32_t set_thread_area(UserDescriptor &descriptor)
{
	constexpr std::uint32_t ANY_ENTRY = 0xFFFFFFFF;
	constexpr std::uint32_t SELECTOR_SHIFT = 3;
	const std::uint32_t entry = detail::read_gs() >> SELECTOR_SHIFT;	// this layer's: the same selector
	if (descriptor.entry_number != ANY_ENTRY && descriptor.entry_number != entry) {
		return -EINVAL;
	}
	descriptor.entry_number = entry;
	threads::current().program_base = descriptor.base;	// from the system call's end on
	return 0;
}

void enter_own()
{
	auto &thread = threads::current();
	thread.program_gs = detail::read_gs();
	detail::set_base(thread, thread.own_base);
	detail::load_gs(thread.own_gs);
}

void leave_to_program()
{
	auto &thread = threads::current();
	detail::set_base(thread, thread.program_base);
	detail::load_gs(thread.program_gs);
}

void forget_thread_area()
{
	auto &thread = threads::current();
	thread.own_gs = detail::read_gs();
	thread.own_base = qos::runtime::thread_storage::current();
	thread.base_now = thread.own_base;
	thread.program_gs = detail::USER_DATA;
	thread.program_base = 0;
}

#endif

} // namespace linux_layer::memory
