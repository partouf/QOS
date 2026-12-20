// Devices' memory mapped for modules (see qos/kernel/device_memory.h)
#include "qos/kernel/device_memory.h"
#include "qos/kernel/frames.h"
#include "qos/kernel/paging.h"
#include "qos/memory.h"
#include "qos/spinlock.h"

#include <cstdint>

namespace qos::device_memory::detail {

constexpr std::uint32_t FLAGS = paging::WRITABLE | paging::CACHE_DISABLE | paging::WRITE_THROUGH | paging::NO_EXECUTE;
constexpr std::uint64_t FOUR_GB = 0x100000000;	// no device here has anything above

const BootInfo *boot_info;
SpinLock lock;	// next and the mapping of a new range
std::uintptr_t next = paging::DEVICE_AREA_START;

// Whether [start, end) overlaps RAM the memory map calls usable
constexpr std::uint32_t RAM_FLAGS = paging::WRITABLE | paging::NO_EXECUTE;

// Map length bytes (whole pages) from first_frame at the next free place in
// the window, with flags; its start, 0 if it doesn't fit (lock held)
std::uintptr_t map_held(const std::uint64_t first_frame, const std::uint64_t length, const std::uint32_t flags)
{
	if (length > paging::DEVICE_AREA_END - next) {
		return 0;
	}
	const auto start = next;
	for (std::uint64_t offset = 0; offset < length; offset += paging::PAGE_SIZE) {
		if (!paging::map(start + offset, frames::frame_at(first_frame + offset), flags)) {
			return 0;	// the pages mapped so far stay: the kernel area's tables never need a frame
		}
	}
	next = start + length;
	return start;
}

bool is_usable_ram(const std::uint64_t start, const std::uint64_t end)
{
	for (std::uint32_t i = 0; i < boot_info->memory_map_count; ++i) {
		const auto &range = boot_info->memory_map[i];
		if (range.type == MemoryRange::USABLE && start < range.base + range.length && range.base < end) {
			return true;
		}
	}
	return false;
}

std::uintptr_t map_device(const std::uint64_t physical, const std::uint32_t size, const std::uint32_t flags)
{
	const std::uint64_t end = physical + size;
	if (size == 0 || end > FOUR_GB || boot_info == nullptr || is_usable_ram(physical, end)) {
		return 0;
	}
	const std::uint32_t in_page = physical & (paging::PAGE_SIZE - 1);
	const std::uint64_t first_frame = physical - in_page;
	const std::uint64_t length = (in_page + std::uint64_t{size} + paging::PAGE_SIZE - 1) / paging::PAGE_SIZE * paging::PAGE_SIZE;
	const SpinLock::Hold hold{lock};
	const auto start = map_held(first_frame, length, flags);
	return start == 0 ? 0 : start + in_page;
}

} // namespace qos::device_memory::detail

namespace qos::device_memory {

QOS_CALL void init(const BootInfo &info)
{
	detail::boot_info = &info;
}

QOS_CALL std::uintptr_t map(const std::uint64_t physical, const std::uint32_t size)
{
	return detail::map_device(physical, size, detail::FLAGS);
}

QOS_CALL std::uintptr_t map_combining(const std::uint64_t physical, const std::uint32_t size)
{
	return detail::map_device(physical, size, paging::can_combine_writes()
		? paging::WRITABLE | paging::COMBINE_WRITES | paging::NO_EXECUTE : detail::FLAGS);
}

QOS_CALL std::uintptr_t allocate_contiguous(const std::uint32_t size)
{
	namespace detail = qos::device_memory::detail;
	const std::uint32_t pages = (size + paging::PAGE_SIZE - 1) / paging::PAGE_SIZE;
	if (pages == 0) {
		return 0;
	}
	const auto first_frame = frames::allocate_contiguous(pages);
	if (first_frame == frames::Frame::NONE) {
		return 0;
	}
	std::uintptr_t start;
	{
		const SpinLock::Hold hold{detail::lock};
		start = detail::map_held(frames::low_address(first_frame), std::uint64_t{pages} * paging::PAGE_SIZE, detail::RAM_FLAGS);
	}
	if (start == 0) {
		for (std::uint32_t i = 0; i < pages; ++i) {
			frames::free(frames::after(first_frame, i));
		}
		return 0;
	}
	memset(reinterpret_cast<void *>(start), 0, pages * paging::PAGE_SIZE);
	return start;
}

} // namespace qos::device_memory
