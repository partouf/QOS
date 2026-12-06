// Stacks for QKernel (see qos/kernel/stacks.h)
#include "qos/kernel/stacks.h"
#include "qos/kernel/frames.h"
#include "qos/kernel/paging.h"
#include "qos/spinlock.h"

#include <cstdint>

// Internal to this file
namespace qos::stacks::detail {

std::uintptr_t next_slot = AREA_START;	// constant-initialised: no constructor
constinit SpinLock slot_lock;	// for next_slot: a slot is reserved under it, mapped after

// Reserve the slot for a stack of pages; its guard page, or 0 if the area is full
std::uintptr_t reserve_slot(const std::uint32_t pages)
{
	const SpinLock::Hold hold{slot_lock};
	const std::uintptr_t guard = next_slot;
	const std::uintptr_t bottom = guard + paging::PAGE_SIZE;
	if (pages == 0 || bottom > AREA_END || pages > (AREA_END - bottom) / paging::PAGE_SIZE) {
		return 0;
	}
	next_slot = bottom + pages * paging::PAGE_SIZE;	// the next slot starts with its own guard page
	return guard;
}

// Give a slot back if it is still the last one reserved (else it stays unused)
void return_slot(const std::uintptr_t guard, const std::uint32_t pages)
{
	const SpinLock::Hold hold{slot_lock};
	if (next_slot == guard + paging::PAGE_SIZE + pages * paging::PAGE_SIZE) {
		next_slot = guard;
	}
}

} // namespace qos::stacks::detail

using namespace qos::stacks::detail;

namespace qos::stacks {

QOS_CALL bool allocate(const std::uint32_t pages, Stack &stack)
{
	const std::uintptr_t guard = reserve_slot(pages);
	if (guard == 0) {
		return false;
	}
	const std::uintptr_t bottom = guard + paging::PAGE_SIZE;

	for (std::uint32_t i = 0; i < pages; ++i) {
		const auto frame = frames::allocate();
		if (frame == 0 || !paging::map(bottom + i * paging::PAGE_SIZE, frame, paging::WRITABLE | paging::NO_EXECUTE)) {
			if (frame != 0) {
				frames::free(frame);
			}
			free(Stack{bottom, bottom + i * paging::PAGE_SIZE, i});	// undo the pages mapped so far
			return_slot(guard, pages);
			return false;
		}
	}

	stack = Stack{bottom, bottom + pages * paging::PAGE_SIZE, pages};
	return true;
}

QOS_CALL void free(const Stack &stack)
{
	for (std::uint32_t i = 0; i < stack.pages; ++i) {
		const std::uintptr_t page = stack.bottom + i * paging::PAGE_SIZE;
		std::uintptr_t frame = 0;
		if (paging::translate(page, frame)) {
			paging::unmap(page);
			frames::free(frame);
		}
	}
}

QOS_CALL void call_on_stack(const std::uintptr_t top, void (*function)())
{
	// Keep the old ESP on the new stack, call, then take it back
	asm volatile(
		"mov ecx, esp\n\t"
		"mov esp, %0\n\t"
		"push ecx\n\t"
		"call %1\n\t"
		"pop esp"
		:
		: "r"(top), "r"(function)
		: "eax", "ecx", "edx", "memory", "cc");
}

} // namespace qos::stacks
