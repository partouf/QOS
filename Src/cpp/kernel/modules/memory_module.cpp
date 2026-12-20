// QKernel's module memory: the kernel heap for modules (interface
// qos/modules/memory.h, QKernel's side qos/kernel/heap.h). compile.sh makes
// its import library Output/libmemory.so from QKernel's objects, like
// libdebug.so.
#include "qos/kernel/frames.h"
#include "qos/kernel/device_memory.h"
#include "qos/kernel/heap.h"
#include "qos/kernel/paging.h"
#include "qos/abi/module_api.h"
#include "qos/modules/memory.h"
#include "qos/kernel/symbols.h"

#include <cstdint>

std::uintptr_t memory::allocate(const std::uint32_t size)
{
	return reinterpret_cast<std::uintptr_t>(qos::heap::allocate(size));
}

void memory::free(const std::uintptr_t block)
{
	qos::heap::free(reinterpret_cast<void *>(block));
}

std::uint32_t memory::used()
{
	return qos::heap::used();
}

std::uint32_t memory::mapped()
{
	return qos::heap::mapped();
}

std::uint32_t memory::free_frames()
{
	return qos::frames::free_count();
}

std::uint32_t memory::free_low_frames()
{
	return qos::frames::free_low_count();
}

std::uint32_t memory::usable_frames()
{
	return qos::frames::usable_count();
}

std::uintptr_t memory::map_device(const std::uint32_t address_low, const std::uint32_t address_high, const std::uint32_t size)
{
	return qos::device_memory::map(std::uint64_t{address_high} << 32 | address_low, size);
}

std::uintptr_t memory::map_combining(const std::uint32_t address_low, const std::uint32_t address_high, const std::uint32_t size)
{
	return qos::device_memory::map_combining(std::uint64_t{address_high} << 32 | address_low, size);
}

std::uintptr_t memory::allocate_dma(const std::uint32_t size)
{
	return qos::device_memory::allocate_contiguous(size);
}

std::uint32_t memory::physical(const std::uintptr_t address)
{
	const bool is_kernel_area = address >= qos::paging::KERNEL_AREA_START && address < qos::paging::KERNEL_AREA_END;
	const bool is_heap = address >= qos::paging::KERNEL_HEAP_START && address < qos::paging::KERNEL_HEAP_END;
	if (!is_kernel_area && !is_heap) {
		return 0;
	}
	const auto frame = qos::frames::low_address(qos::paging::frame_at(address));	// a high one: 0, no device could use it
	return frame != 0 ? frame + address % qos::paging::PAGE_SIZE : 0;
}

namespace memory::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<memory::allocate>("allocate", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<memory::free>("free", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<memory::used>("used", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<memory::mapped>("mapped", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<memory::map_device>("map_device", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<memory::map_combining>("map_combining", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<memory::physical>("physical", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<memory::allocate_dma>("allocate_dma", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<memory::free_frames>("free_frames"),
	qos::module_api::export_function<memory::free_low_frames>("free_low_frames"),
	qos::module_api::export_function<memory::usable_frames>("usable_frames"),
};

constexpr qos::module_api::ModuleInfo INFO{
	qos::module_api::MAGIC, qos::module_api::VERSION, qos::module_api::module_name("memory"),
	EXPORTS, sizeof(EXPORTS) / sizeof(EXPORTS[0]), nullptr};

} // namespace memory::detail

namespace qos::heap {

QOS_CALL bool register_exports()
{
	return qos::symbols::register_module(::memory::detail::INFO);
}

} // namespace qos::heap
