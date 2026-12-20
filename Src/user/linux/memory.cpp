// The Linux system calls for memory (memory.h)
#include "memory.h"
#include "files.h"
#include "framebuffer.h"
#include "../compat/posix/shared_memory.h"
#include "threads.h"
#include "translation.h"

#include "qos/runtime/pages.h"
#include "qos/runtime/system_call.h"
#include "qos/runtime/thread_storage.h"

#include <algorithm>
#include <bitset>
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


// [start, end) out of the list: what is left of a range on either side stays
void forget(const std::uintptr_t start, const std::uintptr_t end)
{
	std::vector<Range> left;
	for (const auto &range : maps) {
		if (range.start < std::min(start, range.end)) {
			left.push_back({range.start, std::min(start, range.end)});
		}
		if (std::max(end, range.start) < range.end) {
			left.push_back({std::max(end, range.start), range.end});
		}
	}
	maps = std::move(left);
}

// The pages below the heap taken for the Linux program, by number; and
// this layer's own there (its image: user.ld ends it with .bss, after which
// only the empty .ctors comes)
std::bitset<PAGES_END / qos::runtime::PAGE_SIZE> taken;
// and those placed for libposix's shared memory (memfd_create's maps): not
// the program's, which give_back_pages never touches
std::bitset<PAGES_END / qos::runtime::PAGE_SIZE> placed;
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

qos::syscall::Protection protection_of(const std::uint32_t protection)
{
	return (protection & PROT_EXEC) != 0 ? qos::syscall::Protection::EXECUTABLE
		: (protection & PROT_WRITE) != 0 ? qos::syscall::Protection::WRITABLE : qos::syscall::Protection::READ_ONLY;
}

// A mapping in the pages below the heap: at address (MAP_FIXED) or where
// there is room, length bytes of the file at offset in it (descriptor -1:
// none), with protection
std::intptr_t map_pages(const std::uintptr_t address, const std::uintptr_t length, const std::uint32_t protection,
	const std::uint32_t flags, const std::int32_t descriptor, const std::uint64_t offset)
{
	constexpr std::uint32_t FIXED_NOREPLACE = 0x100000;	// MAP_FIXED_NOREPLACE
	const auto bytes = whole_pages(length);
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
		auto *const into = reinterpret_cast<char *>(start);
		for (std::uintptr_t done = 0; done < length;) {
			const auto read = pread(descriptor, into + done, length - done, static_cast<off_t>(offset + done));
			if (read < 0) {
				give_back_pages(start, count);
				return -translation::linux_error(errno);
			}
			if (read == 0) {
				break;	// the file ends: the rest stays 0
			}
			done += static_cast<std::uintptr_t>(read);
		}
	}
	if (protection_of(protection) != qos::syscall::Protection::WRITABLE
		&& !set_rights(start, count, protection_of(protection))) {
		give_back_pages(start, count);
		return -EACCES;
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
#if defined(__x86_64__)
	if (detail::is_high(start)) {
		if (detail::overlaps(detail::high_taken, start, start + bytes) || detail::overlaps(detail::high_placed, start, start + bytes)
			|| !qos::runtime::map_pages(start, count)) {
			return false;
		}
		detail::add(detail::high_taken, start, start + bytes);
		return true;
	}
#endif
	if (!qos::runtime::map_pages(start, count)) {
		return false;
	}
	for (std::uint32_t i = 0; i < count; ++i) {
		detail::taken.set(start / qos::runtime::PAGE_SIZE + i);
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
	detail::note_rights(start, start + std::uintptr_t{count} * qos::runtime::PAGE_SIZE, qos::syscall::Protection::WRITABLE);
#if defined(__x86_64__)
	if (detail::is_high(start)) {
		const auto end = start + std::uintptr_t{count} * qos::runtime::PAGE_SIZE;
		const auto taken = detail::high_taken;	// a copy: removed from while walked
		for (const auto &range : taken) {
			const auto first = std::max(start, range.start);
			const auto last = std::min(end, range.end);
			if (first < last
				&& qos::runtime::unmap_pages(first, static_cast<std::uint32_t>((last - first) / qos::runtime::PAGE_SIZE))) {
				detail::remove(detail::high_taken, first, last);
			}
		}
		return;
	}
#endif
	detail::for_taken(start, start + std::uintptr_t{count} * qos::runtime::PAGE_SIZE,
		[](const std::uintptr_t first, const std::uint32_t pages) {
			if (qos::runtime::unmap_pages(first, pages)) {
				for (std::uint32_t i = 0; i < pages; ++i) {
					detail::taken.reset(first / qos::runtime::PAGE_SIZE + i);
				}
			}
		});
}

void give_back_all()
{
	give_back_pages(0, PAGES_END / qos::runtime::PAGE_SIZE);
#if defined(__x86_64__)
	const auto taken = detail::high_taken;
	for (const auto &range : taken) {
		give_back_pages(range.start, static_cast<std::uint32_t>((range.end - range.start) / qos::runtime::PAGE_SIZE));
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
		return -EACCES;
	}
	const bool is_screen = (flags & MAP_ANONYMOUS) == 0 && files::is_framebuffer(descriptor);
	if (is_screen) {
		const auto address = framebuffer::map(length);
		if (address < 0 && address > -4096) {
			return address;
		}
		const auto start = static_cast<std::uintptr_t>(address);
		if (!std::ranges::contains(detail::maps, start, &detail::Range::start)) {	// else mapped already
			detail::maps.push_back({start, start + detail::whole_pages(length)});
		}
		return address;
	}
	const bool is_file = (flags & MAP_ANONYMOUS) == 0;
	if (is_file && files::is_memory(descriptor)) {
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
	if (is_file || (flags & (MAP_FIXED | FIXED_NOREPLACE)) != 0 || (protection & PROT_EXEC) != 0) {
		return detail::map_pages(address, length, protection, flags, is_file ? descriptor : -1, offset);
	}
	if (is_hint_free) {
		return detail::map_pages(address, length, protection, flags | FIXED_NOREPLACE, -1, 0);
	}
	// Linux's flags have the values of QOS's C library
	void *memory = mmap(nullptr, length, static_cast<int>(protection), static_cast<int>(flags), -1, 0);
	if (memory == MAP_FAILED) {
		return -translation::linux_error(errno);
	}
	const auto start = reinterpret_cast<std::uintptr_t>(memory);
	detail::maps.push_back({start, start + detail::whole_pages(length)});
	return static_cast<std::intptr_t>(start);
}

std::int32_t unmap(const std::uintptr_t address, const std::uintptr_t length)
{
	if (framebuffer::is_kept(address)) {
		return 0;
	}
	if (address < PAGES_END || detail::is_high(address)) {
		if (munmap(reinterpret_cast<void *>(address), length) == 0) {	// libposix's shared memory, if it is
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
	if (!keeps_old) {
		static_cast<void>(unmap(address, old_bytes));
	}
	return static_cast<std::intptr_t>(target);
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
	give_back_all();
#if defined(__x86_64__)
	detail::high_reserved.clear();
#endif
}

std::int32_t protect(const std::uintptr_t address, const std::uint32_t length, const std::uint32_t protection)
{
	if ((protection & PROT_WRITE) != 0 && (protection & PROT_EXEC) != 0) {
		return -EACCES;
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
		return set_rights(address, pages, wanted) ? 0 : -EACCES;	// kept for remap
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
