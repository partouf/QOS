// QKernel's module memory: the kernel heap for modules (interface
// qos/modules/memory.h, QKernel's side qos/kernel/heap.h). compile.sh makes
// its import library Output/libmemory.so from QKernel's objects, like
// libdebug.so.
#include "qos/kernel/cpu.h"
#include "qos/kernel/frames.h"
#include "qos/kernel/device_memory.h"
#include "qos/kernel/forwarded_calls.h"
#include "qos/kernel/heap.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/program.h"
#include "qos/kernel/shared_pages.h"
#include "qos/abi/module_api.h"
#include "qos/modules/memory.h"
#include "qos/kernel/symbols.h"

#include <algorithm>
#include <cstdint>
#include <span>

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

// A held block's frames are reached through SCRATCH_PAGE, the boot
// processor's (qos/kernel/shared_pages.h): these are carried out there.
// forwarded_calls::call runs them at once on an AP without a program, so
// they check.
bool is_boot_processor()
{
	const auto *const self = qos::cpu::current();
	return self == nullptr || self->number == 0;
}

struct Writing {
	std::uint32_t token;
	std::uint32_t offset;
	std::span<const char> data;
};

struct Reading {
	std::uint32_t token;
	std::uint32_t offset;
	std::span<char> buffer;
};

struct Shrinking {
	std::uint32_t token;
	std::uint32_t size;
};

QOS_CALL std::uint32_t make_there(void *owner)
{
	return is_boot_processor() ? qos::shared_pages::make_held(*static_cast<const std::uint32_t *>(owner)) : 0;
}

QOS_CALL std::uint32_t write_there(void *argument)
{
	const auto &writing = *static_cast<const Writing *>(argument);
	return is_boot_processor() ? qos::shared_pages::write_held(writing.token, writing.offset, writing.data) : 0;
}

QOS_CALL std::uint32_t read_there(void *argument)
{
	const auto &reading = *static_cast<const Reading *>(argument);
	return is_boot_processor() ? qos::shared_pages::read_held(reading.token, reading.offset, reading.buffer) : 0;
}

QOS_CALL std::uint32_t shrink_there(void *argument)
{
	const auto &shrinking = *static_cast<const Shrinking *>(argument);
	return is_boot_processor() && qos::shared_pages::shrink_held(shrinking.token, shrinking.size) ? 1 : 0;
}

QOS_CALL std::uint32_t free_there(void *token)
{
	if (!is_boot_processor()) {
		return 0;
	}
	qos::shared_pages::free_held(*static_cast<const std::uint32_t *>(token));
	return 1;
}

} // namespace memory::detail

std::uint32_t memory::make_held(const std::uint32_t owner)
{
	auto copy = owner;
	return qos::forwarded_calls::call(memory::detail::make_there, &copy);
}

std::uint32_t memory::write_held(const std::uint32_t token, const std::uint32_t offset, const std::span<const char> data)
{
	std::uint32_t done = 0;
	while (done < data.size()) {
		const auto part = static_cast<std::uint32_t>(std::min<std::size_t>(data.size() - done, PART));
		memory::detail::Writing writing{token, offset + done, data.subspan(done, part)};
		const auto written = qos::forwarded_calls::call(memory::detail::write_there, &writing);
		done += written;
		if (written < part) {
			break;
		}
	}
	return done;
}

std::uint32_t memory::read_held(const std::uint32_t token, const std::uint32_t offset, const std::span<char> buffer)
{
	std::uint32_t done = 0;
	while (done < buffer.size()) {
		const auto part = static_cast<std::uint32_t>(std::min<std::size_t>(buffer.size() - done, PART));
		memory::detail::Reading reading{token, offset + done, buffer.subspan(done, part)};
		const auto read = qos::forwarded_calls::call(memory::detail::read_there, &reading);
		done += read;
		if (read < part) {
			break;
		}
	}
	return done;
}

bool memory::shrink_held(const std::uint32_t token, const std::uint32_t size)
{
	memory::detail::Shrinking shrinking{token, size};
	return qos::forwarded_calls::call(memory::detail::shrink_there, &shrinking) != 0;
}

void memory::free_held(const std::uint32_t token)
{
	auto copy = token;
	static_cast<void>(qos::forwarded_calls::call(memory::detail::free_there, &copy));
}

std::uint32_t memory::held_pages(const std::uint32_t owner)
{
	return qos::shared_pages::held_pages(owner);
}

std::uint32_t memory::held_room(const std::uint32_t owner)
{
	const auto *const caller = qos::program::current();
	const std::uint64_t free = qos::frames::free_count();
	if (caller == nullptr) {
		return static_cast<std::uint32_t>(free);
	}
	const auto room = qos::program::data_room(*caller) / qos::paging::PAGE_SIZE;
	const std::uint64_t held = qos::shared_pages::held_pages(owner);
	return static_cast<std::uint32_t>(std::min(free, room > held ? room - held : 0));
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
	qos::module_api::export_function<memory::make_held>("make_held", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<memory::write_held>("write_held", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<memory::read_held>("read_held", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<memory::shrink_held>("shrink_held", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<memory::free_held>("free_held", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<memory::held_pages>("held_pages", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<memory::held_room>("held_room", qos::module_api::MODULES_ONLY),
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
