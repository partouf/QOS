// Devices' memory mapped for modules (see qos/kernel/device_memory.h)
#include "qos/kernel/device_memory.h"
#include "qos/kernel/paging.h"
#include "qos/spinlock.h"

#include <cstdint>

namespace qos::device_memory::detail {

constexpr std::uint32_t FLAGS = paging::WRITABLE | paging::CACHE_DISABLE | paging::WRITE_THROUGH | paging::NO_EXECUTE;
constexpr std::uint64_t FOUR_GB = 0x100000000;	// paging::map takes 32-bit frames

const BootInfo *boot_info;
SpinLock lock;	// next and the mapping of a new range
std::uintptr_t next = paging::DEVICE_AREA_START;

// Whether [start, end) overlaps RAM the memory map calls usable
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

} // namespace qos::device_memory::detail

namespace qos::device_memory {

QOS_CALL void init(const BootInfo &info)
{
	detail::boot_info = &info;
}

QOS_CALL std::uintptr_t map(const std::uint64_t physical, const std::uint32_t size)
{
	namespace detail = qos::device_memory::detail;
	const std::uint64_t end = physical + size;
	if (size == 0 || end > detail::FOUR_GB || detail::boot_info == nullptr || detail::is_usable_ram(physical, end)) {
		return 0;
	}
	const std::uint32_t in_page = physical & (paging::PAGE_SIZE - 1);
	const std::uint64_t first_frame = physical - in_page;
	const std::uint64_t length = (in_page + std::uint64_t{size} + paging::PAGE_SIZE - 1) / paging::PAGE_SIZE * paging::PAGE_SIZE;
	const SpinLock::Hold hold{detail::lock};
	if (length > paging::DEVICE_AREA_END - detail::next) {
		return 0;
	}
	const auto start = detail::next;
	for (std::uint64_t offset = 0; offset < length; offset += paging::PAGE_SIZE) {
		if (!paging::map(start + offset, static_cast<std::uintptr_t>(first_frame + offset), detail::FLAGS)) {
			return 0;	// the pages mapped so far stay: the kernel area's tables never need a frame
		}
	}
	detail::next = start + length;
	return start + in_page;
}

} // namespace qos::device_memory
