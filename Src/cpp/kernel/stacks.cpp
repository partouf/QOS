// Stacks for QKernel (see qos/kernel/stacks.h)
#include "qos/kernel/stacks.h"
#include "qos/kernel/frames.h"
#include "qos/kernel/paging.h"

#include <cstdint>

// Internal to this file
namespace qos::stacks::detail {

std::uintptr_t next_slot = AREA_START;	// constant-initialised: no constructor

} // namespace qos::stacks::detail

using namespace qos::stacks::detail;

namespace qos::stacks {

QOS_CALL bool allocate(const std::uint32_t pages, Stack &stack)
{
	const std::uintptr_t guard = next_slot;
	const std::uintptr_t bottom = guard + paging::PAGE_SIZE;
	if (pages == 0 || pages > (AREA_END - bottom) / paging::PAGE_SIZE) {
		return false;
	}

	for (std::uint32_t i = 0; i < pages; ++i) {
		const auto frame = frames::allocate();
		if (frame == 0 || !paging::map(bottom + i * paging::PAGE_SIZE, frame, paging::WRITABLE)) {
			if (frame != 0) {
				frames::free(frame);
			}
			free(Stack{bottom, bottom + i * paging::PAGE_SIZE, i});	// undo the pages mapped so far
			return false;
		}
	}

	next_slot = bottom + pages * paging::PAGE_SIZE;	// the next slot starts with its own guard page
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
