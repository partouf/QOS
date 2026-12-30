// Running code in ring 3 (see qos/kernel/usermode.h)
#include "qos/kernel/usermode.h"
#include "qos/cpuid.h"
#include "qos/kernel/program.h"
#include "qos/kernel/program_alarm.h"
#include "qos/kernel/cpu.h"
#include "qos/kernel/fpu.h"
#include "qos/kernel/gdt.h"
#include "qos/kernel/stacks.h"
#include "qos/kernel/threads.h"
#include "qos/abi/syscall.h"
#include "qos/modules/threads.h"

#include <cstdint>

extern "C" {
QOS_CALL std::uint32_t enter_user(std::uintptr_t entry, std::uintptr_t user_stack, std::uintptr_t *return_esp);
[[noreturn]] QOS_CALL void exit_to_kernel(std::uint32_t code, std::uintptr_t return_esp);
}

namespace qos::usermode::detail {

constexpr std::uint32_t KERNEL_STACK_PAGES = 4;

} // namespace qos::usermode::detail

using namespace qos::usermode::detail;

namespace qos::usermode {

QOS_CALL bool prepare(const std::uint32_t cpu)
{
	auto &core = cpu::get(cpu);
	auto &stack = core.kernel_stack;
	if (stack.top != 0) {
		return true;
	}
	if (!stacks::allocate(KERNEL_STACK_PAGES, stack)) {
		return false;
	}
	gdt::set_kernel_stack(core.gdt, stack.top);
	return true;
}

QOS_CALL std::uint32_t run(const paging::Space space, const std::uintptr_t entry, const std::uintptr_t user_stack_top,
	const ThreadData thread_data)
{
	auto &self = cpu::here();
	if (self.kernel_stack.top == 0) {
		return syscall::ERROR;	// prepare() wasn't called for this processor
	}
	paging::activate(space);
	set_thread_data(thread_data);	// NO_THREAD_DATA: not what ran here before
	fpu::clean();
	program_alarm::swap(program_alarm::NONE);
	const auto code = enter_user(entry, user_stack_top, &self.return_esp);
	paging::activate(paging::kernel_space());
	self.return_esp = 0;
	program_alarm::swap(program_alarm::NONE);	// the program's
	return code;
}

QOS_CALL std::uintptr_t swap_return(const std::uintptr_t new_return_esp)
{
	auto &slot = cpu::here().return_esp;
	const auto old = slot;
	slot = new_return_esp;
	return old;
}

#if defined(__x86_64__)
// 64-bit programs reach their thread's storage through FS, whose base is the
// FS_BASE MSR (a segment's base counts for nothing in 64-bit mode); QKernel
// never loads FS, which would set the base anew. gs stays 0. GS's base, the
// layer's, is GS_BASE: QKernel never loads GS either, and its SYSCALL entry
// swaps GS (SWAPGS) only for a moment, so in here GS_BASE is the program's.
constexpr std::uint32_t MSR_FS_BASE = 0xC0000100;
constexpr std::uint32_t MSR_GS_BASE = 0xC0000101;

QOS_CALL ThreadData thread_data()
{
	const auto &self = cpu::here();
	return {0, self.thread_base, self.layer_base};
}

QOS_CALL void set_thread_data(const ThreadData data)
{
	auto &self = cpu::here();
	self.thread_base = data.base;
	self.layer_base = data.layer_base;
	cpuid::write_msr(MSR_FS_BASE, data.base);
	cpuid::write_msr(MSR_GS_BASE, data.layer_base);
}

QOS_CALL std::uint32_t set_thread_base(const std::uintptr_t base, const Base which)
{
	auto data = thread_data();
	switch (which) {
	case Base::THREAD: data.base = base; break;
	case Base::LAYER: data.layer_base = base; break;
	default: return syscall::ERROR;
	}
	set_thread_data(data);
	return 0;	// nothing to load: the bases are the MSRs' already
}
#else
QOS_CALL ThreadData thread_data()
{
	std::uint32_t gs;
	asm volatile("mov %0, gs" : "=r"(gs));
	return {gs & 0xFFFF, cpu::here().thread_base};
}

QOS_CALL void set_thread_data(const ThreadData data)
{
	auto &self = cpu::here();
	self.thread_base = data.base;
	gdt::set_thread_base(self.gdt, data.base);
	asm volatile("mov gs, %0" : : "r"(data.gs) : "memory");	// after the base: loading it reads the entry
}

QOS_CALL std::uint32_t set_thread_base(const std::uintptr_t base, const Base which)
{
	if (which != Base::THREAD) {
		return syscall::ERROR;	// no layer base: GS is the thread's
	}
	set_thread_data({thread_data().gs, base});
	return gdt::THREAD_DATA | gdt::RPL_USER;
}
#endif

bool running()
{
	return cpu::here().return_esp != 0;
}

QOS_CALL void exit(const std::uint32_t code)
{
	exit_to_kernel(code, cpu::here().return_esp);
}

QOS_CALL void end_if_asked(const std::uint32_t cs)
{
	constexpr std::uint32_t RING_MASK = 3;
	if ((cs & RING_MASK) != RING_MASK || !running()) {
		return;
	}
	const auto *program = program::current();
	if (program != nullptr && __atomic_load_n(&program->is_ending, __ATOMIC_ACQUIRE) != 0) {
		exit(threads::current_id() == ::threads::MAIN ? program->ending_code : ENDED_BY + SIGNAL_KILL);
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
