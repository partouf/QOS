#pragma once

// Stacks for QKernel: frames from qos::frames, mapped by qos::paging.
//
// Each stack lives in its own slot of the stack area: one guard page that
// is never mapped, then the stack pages. A stack grows down from top; when
// it runs past bottom it hits the guard page and the CPU raises #PF
// instead of overwriting whatever lies below.
//
// Note: the exception frame of that #PF is pushed onto the same, full
// stack, so it faults again (#DF) and the machine resets. Reporting a
// stack overflow needs #DF to run on a stack of its own (task gate + TSS).
//
// Slots are handed out in order and not reused yet: free() returns the
// frames, not the address space.

#include "qos/qos.h"
#include "qos/kernel/paging.h"

#include <cstdint>

namespace qos::stacks {

// In the kernel area, which every address space shares (qos/kernel/paging.h)
constexpr std::uintptr_t AREA_START = paging::KERNEL_AREA_START;
constexpr std::uintptr_t AREA_END = paging::MODULE_AREA_START;

struct Stack {
	std::uintptr_t bottom;	// lowest address of the stack (the guard page is just below)
	std::uintptr_t top;	// one past the highest address: the initial ESP
	std::uint32_t pages;
};

// Map a new stack of pages * 4KB; false if frames or address space run out
QOS_CALL bool allocate(std::uint32_t pages, Stack &stack);

// Unmap the stack and give its frames back
QOS_CALL void free(const Stack &stack);

// Call function with ESP = top, then switch back to the current stack
QOS_CALL void call_on_stack(std::uintptr_t top, void (*function)());

} // namespace qos::stacks
