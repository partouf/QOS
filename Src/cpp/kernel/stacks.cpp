// Stacks for QKernel (see qos/kernel/stacks.h)
#include "qos/kernel/stacks.h"
#include "qos/kernel/frames.h"
#include "qos/kernel/paging.h"
#include "qos/spinlock.h"

#include <cstdint>

// Internal to this file
namespace qos::stacks::detail {

struct FreedSlot {
	std::uintptr_t guard;	// 0: none
	std::uint32_t pages;
};

std::uintptr_t next_slot = AREA_START;	// constant-initialised: no constructor
constinit FreedSlot freed[FREED_SLOTS] = {};	// slots of freed stacks, unmapped
constinit SpinLock slot_lock;	// for next_slot and freed: a slot is reserved under it, mapped after

// Reserve the slot for a stack of pages: a freed one of that size first, else
// a new one; its guard page, or 0 if the area is full
std::uintptr_t reserve_slot(const std::uint32_t pages)
{
	const SpinLock::Hold hold{slot_lock};
	for (auto &slot : freed) {
		if (slot.guard != 0 && slot.pages == pages) {
			const std::uintptr_t guard = slot.guard;
			slot = FreedSlot{};
			return guard;
		}
	}
	const std::uintptr_t guard = next_slot;
	const std::uintptr_t bottom = guard + paging::PAGE_SIZE;
	if (pages == 0 || bottom > AREA_END || pages > (AREA_END - bottom) / paging::PAGE_SIZE) {
		return 0;
	}
	next_slot = bottom + pages * paging::PAGE_SIZE;	// the next slot starts with its own guard page
	return guard;
}

// Give an unmapped slot back: the end of the area if it is the last one
// reserved, else kept for reuse (unused if there is no room to keep it)
void return_slot(const std::uintptr_t guard, const std::uint32_t pages)
{
	const SpinLock::Hold hold{slot_lock};
	if (next_slot == guard + paging::PAGE_SIZE + pages * paging::PAGE_SIZE) {
		next_slot = guard;
		return;
	}
	for (auto &slot : freed) {
		if (slot.guard == 0) {
			slot = FreedSlot{guard, pages};
			return;
		}
	}
}

// Unmap pages from bottom and give their frames back
void unmap_pages(const std::uintptr_t bottom, const std::uint32_t pages)
{
	for (std::uint32_t i = 0; i < pages; ++i) {
		const std::uintptr_t page = bottom + i * paging::PAGE_SIZE;
		if (const auto frame = paging::frame_at(page); frame != frames::Frame::NONE) {
			paging::unmap(page);
			frames::free(frame);
		}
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
		const auto frame = frames::allocate_low();
		if (frame == frames::Frame::NONE || !paging::map(bottom + i * paging::PAGE_SIZE, frame, paging::WRITABLE | paging::NO_EXECUTE)) {
			if (frame != frames::Frame::NONE) {
				frames::free(frame);
			}
			unmap_pages(bottom, i);	// undo the pages mapped so far
			return_slot(guard, pages);
			return false;
		}
	}

	stack = Stack{bottom, bottom + pages * paging::PAGE_SIZE, pages};
	return true;
}

QOS_CALL void free(const Stack &stack)
{
	if (stack.pages == 0) {
		return;
	}
	unmap_pages(stack.bottom, stack.pages);
	return_slot(stack.bottom - paging::PAGE_SIZE, stack.pages);
}

QOS_CALL void call_on_stack(const std::uintptr_t top, void (*function)())
{
	// Keep the old ESP on the new stack, call, then take it back
#if defined(__x86_64__)
	// twice: RSP 16-byte aligned at the call, as the System V ABI wants
	asm volatile(
		"mov rcx, rsp\n\t"
		"mov rsp, %0\n\t"
		"push rcx\n\t"
		"push rcx\n\t"
		"call %1\n\t"
		"pop rsp"
		:
		: "r"(top), "r"(function)
		: "rax", "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11", "memory", "cc");
#else
	asm volatile(
		"mov ecx, esp\n\t"
		"mov esp, %0\n\t"
		"push ecx\n\t"
		"call %1\n\t"
		"pop esp"
		:
		: "r"(top), "r"(function)
		: "eax", "ecx", "edx", "memory", "cc");
#endif
}

} // namespace qos::stacks
