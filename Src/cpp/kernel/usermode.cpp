// Running code in ring 3 (see qos/kernel/usermode.h)
#include "qos/kernel/usermode.h"
#include "qos/kernel/program.h"
#include "qos/kernel/cpu.h"
#include "qos/kernel/gdt.h"
#include "qos/kernel/stacks.h"
#include "qos/abi/syscall.h"

#include <cstdint>

extern "C" {
QOS_CALL std::uint32_t enter_user(std::uintptr_t entry, std::uintptr_t user_stack, std::uint32_t *return_esp);
[[noreturn]] QOS_CALL void exit_to_kernel(std::uint32_t code, std::uint32_t return_esp);
}

// Internal to this file
namespace qos::usermode::detail {

constexpr std::uint32_t KERNEL_STACK_PAGES = 4;

// Per processor (its number): where EXIT returns to (the kernel's ESP
// inside enter_user), 0 when no program runs there; the kernel stack for
// system calls from ring 3 there. .bss, no constructors.
std::uint32_t return_esp[cpu::MAX_CPUS];
qos::stacks::Stack kernel_stack[cpu::MAX_CPUS];

// The number of the processor that calls it (0 before qos::smp has a table)
std::uint32_t this_cpu()
{
	const auto *self = cpu::current();
	return self != nullptr ? self->number : 0;
}

} // namespace qos::usermode::detail

using namespace qos::usermode::detail;

namespace qos::usermode {

QOS_CALL bool prepare(const std::uint32_t cpu)
{
	if (kernel_stack[cpu].top != 0) {
		return true;
	}
	if (!stacks::allocate(KERNEL_STACK_PAGES, kernel_stack[cpu])) {
		return false;
	}
	gdt::set_kernel_stack(cpu, kernel_stack[cpu].top);
	return true;
}

QOS_CALL std::uint32_t run(const paging::Space space, const std::uintptr_t entry, const std::uintptr_t user_stack_top)
{
	const auto cpu = this_cpu();
	if (kernel_stack[cpu].top == 0) {
		return syscall::ERROR;	// prepare() wasn't called for this processor
	}
	paging::activate(space);
	const auto code = enter_user(entry, user_stack_top, &return_esp[cpu]);
	paging::activate(paging::kernel_space());
	return_esp[cpu] = 0;
	return code;
}

QOS_CALL std::uint32_t swap_return(const std::uint32_t new_return_esp)
{
	auto &slot = return_esp[this_cpu()];
	const auto old = slot;
	slot = new_return_esp;
	return old;
}

bool running()
{
	return return_esp[this_cpu()] != 0;
}

QOS_CALL void exit(const std::uint32_t code)
{
	exit_to_kernel(code, return_esp[this_cpu()]);
}

QOS_CALL void end_if_asked(const std::uint32_t cs)
{
	constexpr std::uint32_t RING_MASK = 3;
	if ((cs & RING_MASK) != RING_MASK || !running()) {
		return;
	}
	const auto *program = program::current();
	if (program != nullptr && __atomic_load_n(&program->is_ending, __ATOMIC_ACQUIRE) != 0) {
		exit(ENDED_BY + SIGNAL_KILL);
	}
}

QOS_CALL void end_faulting(const idt::Frame &frame)
{
	constexpr std::uint32_t RING_MASK = 3;
	constexpr std::uint32_t DIVIDE = 0;
	constexpr std::uint32_t INVALID_OPCODE = 6;
	constexpr std::uint32_t X87 = 16;
	constexpr std::uint32_t SIMD = 19;
	if ((frame.cs & RING_MASK) != RING_MASK || !running()) {
		return;	// the kernel's: the processor halts
	}
	const std::uint32_t signal = frame.vector == INVALID_OPCODE ? SIGNAL_ILLEGAL
		: frame.vector == DIVIDE || frame.vector == X87 || frame.vector == SIMD ? SIGNAL_ARITHMETIC
		: SIGNAL_SEGMENTATION;
	exit(ENDED_BY + signal);
}

} // namespace qos::usermode
