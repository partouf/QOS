// The Linux system calls for memory (memory.h)
#include "memory.h"
#include "files.h"
#include "framebuffer.h"
#include "translation.h"

#include "qos/runtime/pages.h"
#include "qos/runtime/system_call.h"

#include <algorithm>
#include <cerrno>
#include <sys/mman.h>
#include <utility>
#include <vector>

namespace linux_layer::memory::detail {

struct Range {
	std::uintptr_t start;
	std::uintptr_t end;
};
std::vector<Range> maps;	// what map() gave and unmap() didn't take back

std::uint32_t thread_base;	// the last set_thread_area's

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

} // namespace linux_layer::memory::detail

namespace linux_layer::memory {

std::int32_t map(const std::uint32_t length, const std::uint32_t protection, const std::uint32_t flags,
	const std::uint32_t descriptor)
{
	if ((protection & PROT_EXEC) != 0) {
		return -EACCES;
	}
	const bool is_screen = (flags & MAP_ANONYMOUS) == 0 && files::is_framebuffer(static_cast<int>(descriptor));
	if (is_screen) {
		const auto address = framebuffer::map(length);
		if (address < 0 && address > -4096) {
			return address;
		}
		const auto start = static_cast<std::uint32_t>(address);
		if (!std::ranges::contains(detail::maps, start, &detail::Range::start)) {	// else mapped already
			detail::maps.push_back({start, start + detail::whole_pages(length)});
		}
		return address;
	}
	// Linux's flags have the values of QOS's C library
	void *memory = mmap(nullptr, length, static_cast<int>(protection), static_cast<int>(flags), static_cast<int>(descriptor), 0);
	if (memory == MAP_FAILED) {
		return -translation::linux_error(errno);
	}
	const auto address = reinterpret_cast<std::uintptr_t>(memory);
	detail::maps.push_back({address, address + detail::whole_pages(length)});
	return static_cast<std::int32_t>(address);
}

std::int32_t unmap(const std::uintptr_t address, const std::uint32_t length)
{
	if (framebuffer::is_kept(address)) {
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
		munmap(reinterpret_cast<void *>(range.start), range.end - range.start);
	}
	detail::maps.clear();
}

std::int32_t protect(const std::uintptr_t address, const std::uint32_t length, const std::uint32_t protection)
{
	if ((protection & PROT_WRITE) != 0 && (protection & PROT_EXEC) != 0) {
		return -EACCES;
	}
	const auto wanted = (protection & PROT_EXEC) != 0 ? qos::syscall::Protection::EXECUTABLE
		: (protection & PROT_WRITE) != 0 ? qos::syscall::Protection::WRITABLE : qos::syscall::Protection::READ_ONLY;
	const auto pages = length / qos::runtime::PAGE_SIZE + (length % qos::runtime::PAGE_SIZE != 0 ? 1 : 0);
	return length == 0 || qos::runtime::protect_pages(address, pages, wanted) ? 0 : -EACCES;
}

std::int32_t set_thread_area(UserDescriptor &descriptor)
{
	constexpr std::uint32_t ANY_ENTRY = 0xFFFFFFFF;
	constexpr std::uint32_t SELECTOR_SHIFT = 3;
	static std::uint32_t entry = ANY_ENTRY;	// the same for every thread
	if (descriptor.entry_number != ANY_ENTRY && descriptor.entry_number != entry) {
		return -EINVAL;
	}
	entry = qos::runtime::system_call(qos::syscall::SET_THREAD_BASE, descriptor.base) >> SELECTOR_SHIFT;
	descriptor.entry_number = entry;
	detail::thread_base = descriptor.base;
	return 0;
}

ThreadArea thread_area()
{
	std::uint32_t gs;
	asm volatile("mov %0, gs" : "=r"(gs));
	return {gs & 0xFFFF, detail::thread_base};
}

void restore_thread_area(const ThreadArea area)
{
	qos::runtime::system_call(qos::syscall::SET_THREAD_BASE, area.base);
	asm volatile("mov gs, %0" : : "r"(area.gs) : "memory");
}

void forget_thread_area()
{
	detail::thread_base = 0;
	qos::runtime::system_call(qos::syscall::SET_THREAD_BASE, 0);
}

} // namespace linux_layer::memory
