// The program's timers while it computes: QKernel interrupts the thread at the
// time of the next one (INTERRUPT_AT), and its signal's handler runs there
// (Docs/LinuxPrograms.md, "Timers"). 64-bit only: elsewhere at the next
// system call.
#include "children.h"
#include "memory.h"
#include "threads.h"

#include "qos/abi/syscall.h"
#include "qos/runtime/clock.h"
#include "qos/runtime/floating_point.h"
#include "qos/runtime/system_call.h"

#include <alloca.h>
#include <atomic>
#include <cstddef>
#include <cstdint>

#if defined(__x86_64__)
namespace linux_layer::threads::detail {

// Where the interrupted thread goes on, every register but RIP and RFLAGS
// still its own. Nothing goes on the program's stack (it may be small, and
// has a red zone): on the entry stack, below what is in use of it; and that
// is below RSP's red zone if this layer itself was interrupted. The same
// frame as a system call's (children::Frame, and the program's RSP), and
// above it one for IRET, which takes all of RIP, RFLAGS and RSP back at once.
extern "C" void linux_interrupted_entry();
extern "C" const char linux_system_call_entry_end[];
static_assert(offsetof(EntryStack, bottom) == 0 && offsetof(EntryStack, top) == 8 && offsetof(EntryStack, end) == 16
	&& offsetof(EntryStack, rax) == 24 && offsetof(EntryStack, interrupted) == 32 && offsetof(EntryStack, thread) == 56);
asm(R"(
	.globl linux_interrupted_entry
	.type linux_interrupted_entry, @function
linux_interrupted_entry:
	mov qword ptr gs:[24], rax
	mov rax, rsp
	cmp rax, qword ptr gs:[0]
	jb 1f
	cmp rax, qword ptr gs:[16]
	ja 1f
	lea rsp, [rsp - 128]
	jmp 2f
1:	mov rsp, qword ptr gs:[8]
2:	and rsp, -16
	mov eax, ss
	push rax
	push qword ptr gs:[40]
	push qword ptr gs:[48]
	mov eax, cs
	push rax
	push qword ptr gs:[32]
	push r11
	push rcx
	push qword ptr gs:[40]
	push qword ptr gs:[32]
	push qword ptr gs:[48]
	push r9
	push r8
	push r10
	push rdx
	push rsi
	push rdi
	push qword ptr gs:[24]
	push rbx
	push r12
	push r13
	push r14
	push r15
	push rbp
	mov rdi, rsp
	mov rsi, qword ptr gs:[56]
	mov rbp, rsp
	and rsp, -16
	call linux_interrupted
	mov rsp, rbp
	pop rbp
	pop r15
	pop r14
	pop r13
	pop r12
	pop rbx
	pop rax
	pop rdi
	pop rsi
	pop rdx
	pop r10
	pop r8
	pop r9
	lea rsp, [rsp + 24]
	pop rcx
	pop r11
	iretq
)");

void interrupt_at(Thread &thread, const std::int64_t time)
{
	thread.interrupted_at = time;	// before the call: the interrupt may come at once, and set it anew
	qos::runtime::system_call(qos::syscall::INTERRUPT_AT, reinterpret_cast<std::uintptr_t>(&linux_interrupted_entry),
		reinterpret_cast<std::uintptr_t>(&thread.entry_stack.interrupted), static_cast<std::uintptr_t>(time));
}

bool is_in_layer(const Thread &thread, const children::Frame &frame)
{
	const auto stack = *(&frame.back_to + 1);
	const auto &own = thread.entry_stack;
	return (stack >= own.bottom && stack <= own.end)
		|| (frame.back_to >= reinterpret_cast<std::uintptr_t>(&linux_system_call_entry)
			&& frame.back_to < reinterpret_cast<std::uintptr_t>(linux_system_call_entry_end));
}

[[gnu::noinline]] void handle_interrupt(const children::Frame &frame, Thread &thread)
{
	if (is_in_layer(thread, frame)) {
		// anything may be half done here, the lock held: the end of the
		// call looks at the timers, or, past that, a moment later
		constexpr std::int64_t A_MOMENT = 100000;	// nanoseconds
		thread.interrupted_at = 0;
		if (!thread.is_in_call) {
			const auto time = qos::runtime::clock::monotonic();
			interrupt_at(thread, (time.has_value() ? time->count() : 0) + A_MOMENT);
		}
		return;
	}
	thread.is_in_call = true;
	thread.interrupted_at = 0;
	memory::enter_own();
	lock();
	const auto *const outer_call = thread.call;
	thread.call = &frame.registers;
	deliver_pending();
	thread.call = outer_call;
	go_on_in_program();
}

// No register of the program's but the general ones is saved before this:
// nothing here may change another until save(). (No stack protector: with
// this target the compiler takes its guard from FS, the program's)
extern "C" [[gnu::used, gnu::no_stack_protector, gnu::target("general-regs-only")]] void linux_interrupted(const children::Frame &frame, Thread &thread)
{
	auto *const registers = alloca(qos::runtime::floating_point::room());
	qos::runtime::floating_point::save(registers);
	handle_interrupt(frame, thread);
	qos::runtime::floating_point::restore(registers);
}

} // namespace linux_layer::threads::detail

namespace linux_layer::threads {

void go_on_in_program()
{
	constexpr std::int64_t SLACK = 10000;	// nanoseconds; not worth a system call
	auto &thread = current();
	const auto next = next_interruption();
	unlock();
	memory::leave_to_program();
	thread.is_in_call = false;	// from here on an interrupt in this layer comes again
	std::atomic_signal_fence(std::memory_order_seq_cst);
	const auto armed = thread.interrupted_at;
	if (next != 0 && (armed == 0 || next < armed - SLACK)) {
		detail::interrupt_at(thread, next);
	}
}

} // namespace linux_layer::threads
#else
namespace linux_layer::threads {

void go_on_in_program()
{
	unlock();
	memory::leave_to_program();
}

} // namespace linux_layer::threads
#endif
