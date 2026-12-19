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
	return (length + qos::runtime::PAGE_SIZE - 1) & ~(qos::runtime::PAGE_SIZE - 1);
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
constexpr std::uintptr_t LOWEST = 0x400000;	// what free_pages hands out starts here

bool is_own(const std::uintptr_t page)
{
	return page >= (reinterpret_cast<std::uintptr_t>(__code_start) & ~(qos::runtime::PAGE_SIZE - 1))
		&& page < whole_pages(reinterpret_cast<std::uintptr_t>(__ctors_end));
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
		if (address % qos::runtime::PAGE_SIZE != 0 || address + bytes > PAGES_END || address + bytes < address) {
			return -EINVAL;
		}
		for (auto page = address; page < address + bytes; page += qos::runtime::PAGE_SIZE) {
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
		&& !qos::runtime::protect_pages(start, count, protection_of(protection))) {
		give_back_pages(start, count);
		return -EACCES;
	}
	return static_cast<std::intptr_t>(start);
}

} // namespace linux_layer::memory::detail

namespace linux_layer::memory {

bool take_pages(const std::uintptr_t start, const std::uint32_t count)
{
	if (start + std::uintptr_t{count} * qos::runtime::PAGE_SIZE > PAGES_END || !qos::runtime::map_pages(start, count)) {
		return false;
	}
	for (std::uint32_t i = 0; i < count; ++i) {
		detail::taken.set(start / qos::runtime::PAGE_SIZE + i);
	}
	return true;
}

std::uintptr_t free_pages(const std::uint32_t count)
{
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
			for (std::uint32_t i = 0; start != 0 && i < count; ++i) {
				detail::placed.set(start / qos::runtime::PAGE_SIZE + i);
			}
			return start;
		},
		[](const std::uintptr_t start, const std::uint32_t count) {
			for (std::uint32_t i = 0; i < count; ++i) {
				detail::placed.reset(start / qos::runtime::PAGE_SIZE + i);
			}
		});
}

void give_back_pages(const std::uintptr_t start, const std::uint32_t count)
{
	detail::for_taken(start, start + std::uintptr_t{count} * qos::runtime::PAGE_SIZE,
		[](const std::uintptr_t first, const std::uint32_t pages) {
			if (qos::runtime::unmap_pages(first, pages)) {
				for (std::uint32_t i = 0; i < pages; ++i) {
					detail::taken.reset(first / qos::runtime::PAGE_SIZE + i);
				}
			}
		});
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
	if (is_file || (flags & (MAP_FIXED | FIXED_NOREPLACE)) != 0 || (protection & PROT_EXEC) != 0) {
		return detail::map_pages(address, length, protection, flags, is_file ? descriptor : -1, offset);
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
	if (address < PAGES_END) {
		if (munmap(reinterpret_cast<void *>(address), length) == 0) {	// libposix's shared memory, if it is
			return 0;
		}
		if (address % qos::runtime::PAGE_SIZE != 0) {
			return -EINVAL;
		}
		give_back_pages(address, static_cast<std::uint32_t>(detail::whole_pages(length) / qos::runtime::PAGE_SIZE));
		detail::forget(address, address + detail::whole_pages(length));
		return 0;
	}
	const auto result = translation::result_of(munmap(reinterpret_cast<void *>(address), length));
	if (result == 0) {
		detail::forget(address, address + detail::whole_pages(length));
	}
	return result;
}

void unmap_all()
{
	framebuffer::forget_all();
	for (const auto &range : detail::maps) {
		if (range.start >= PAGES_END) {
			munmap(reinterpret_cast<void *>(range.start), range.end - range.start);
		}
	}
	detail::maps.clear();
	give_back_pages(0, PAGES_END / qos::runtime::PAGE_SIZE);
}

std::int32_t protect(const std::uintptr_t address, const std::uint32_t length, const std::uint32_t protection)
{
	if ((protection & PROT_WRITE) != 0 && (protection & PROT_EXEC) != 0) {
		return -EACCES;
	}
	if (address >= PAGES_END) {
		// the heap's (libposix's mmap): always readable and writable, which
		// QKernel doesn't change; glibc asks for its threads' stacks (their
		// guard pages: not kept)
		return (protection & PROT_EXEC) != 0 ? -EACCES : 0;
	}
	const auto wanted = detail::protection_of(protection);
	const auto pages = length / qos::runtime::PAGE_SIZE + (length % qos::runtime::PAGE_SIZE != 0 ? 1 : 0);
	return length == 0 || qos::runtime::protect_pages(address, pages, wanted) ? 0 : -EACCES;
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
