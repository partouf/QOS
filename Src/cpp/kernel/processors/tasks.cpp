// Tasks on shared cores (see qos/kernel/tasks.h, Docs/Cooperative.md)
#include "qos/kernel/tasks.h"
#include "qos/kernel/apic.h"
#include "qos/kernel/clock.h"
#include "qos/kernel/fpu.h"
#include "qos/kernel/gdt.h"
#include "qos/kernel/growing_table.h"
#include "qos/kernel/heap.h"
#include "qos/kernel/program.h"
#include "qos/kernel/program_alarm.h"
#include "qos/kernel/screen.h"
#include "qos/kernel/stacks.h"
#include "qos/kernel/threads.h"
#include "qos/kernel/usermode.h"
#include "qos/spinlock.h"
#include "qos/vga.h"

#include <atomic>
#include <cstdint>
#include <new>
#include <string_view>

namespace qos::tasks::detail {

constexpr std::uint32_t BASE_STACK_PAGES = 2;
constexpr std::uint32_t KERNEL_STACK_PAGES = 4;	// as usermode's
constexpr std::int64_t NANOSECONDS_PER_MICROSECOND = 1000;
constexpr std::uint32_t LONGEST_REST = 100000;	// microseconds (as apic::nap's): a program that is to end sees it after a rest
constexpr std::uint32_t FIRST_EFLAGS = 0x2;	// bit 1 is always 1; interrupts off

enum class TaskState : std::uint8_t {
	FREE,
	TAKEN,		// add() is setting it up
	READY,		// added, or switched out: runs at its turn
	BLOCKED,	// in wait(): skipped until wake() makes it READY again
	ENDED,		// its function returned and the core left its stacks: free_ended() (the BSP) frees them
};

struct Task {
	TaskState state;	// FREE -> READY by add() (lock held), the rest on the core
	cpu::WorkFunction function;
	void *argument;
	stacks::Stack base;	// where function runs
	stacks::Stack kernel;	// system calls from ring 3 (TSS esp0)
	std::uintptr_t esp;	// saved by switch_stack
	std::uintptr_t cr3;
	std::uintptr_t return_esp;	// usermode's (0: not in ring 3)
	program::Program *program;	// program::current while it runs
	usermode::ThreadData thread_data;	// its GS
	threads::Thread *thread;	// threads::current_id's while it runs (nullptr: a program's first thread)
	bool finished;		// its function returned (set on its own stack, read by the scheduler)
	program_alarm::Alarm alarm;	// INTERRUPT_AT's
	std::int64_t rests_until;	// rest(): not its turn before this time (clock::monotonic); 0: at once
	std::uint32_t is_woken;		// wake() during a rest (wait_for): its turn at once (only atomically)
	bool has_floating_point;	// saved in floating_point (else it hasn't run yet: usermode::run starts it with clean ones)
	fpu::State *floating_point;	// made when the place is first used, then kept with it
};

} // namespace qos::tasks::detail

// A shared core's tasks; their states change under its cpu::Cpu::wait_lock
// (add() on the BSP, the scheduler, wake()). The table grows as tasks are
// added (qos/kernel/growing_table.h): the scheduler walks it without the
// lock, and a Waiter keeps a pointer to its task.
struct qos::tasks::SharedCore {
	using Task = detail::Task;
	GrowingTable<Task> tasks;
	Task *current;	// the running task, nullptr in the scheduler (only on the core)
	Task *last;	// the one that ran last (round robin)
	std::uintptr_t scheduler_esp;
};

namespace qos::tasks::detail {

// Saves EFLAGS and the callee-saved registers on this stack and ESP in
// *save, then continues on the stack next (pushed the same way, or a new
// task's first frame): returns there. Interrupts off. (32-bit, regparm:
// save in EAX, next in EDX; 64-bit, System V: RDI, RSI, and the frame
// R15 R14 R13 R12 RBX RBP RFLAGS for the first frame add() builds.)
[[gnu::naked]] QOS_CALL void switch_stack(std::uintptr_t *, std::uintptr_t)
{
#if defined(__x86_64__)
	asm volatile(
		"pushfq\n\t"
		"push rbp\n\t"
		"push rbx\n\t"
		"push r12\n\t"
		"push r13\n\t"
		"push r14\n\t"
		"push r15\n\t"
		"mov [rdi], rsp\n\t"
		"mov rsp, rsi\n\t"
		"pop r15\n\t"
		"pop r14\n\t"
		"pop r13\n\t"
		"pop r12\n\t"
		"pop rbx\n\t"
		"pop rbp\n\t"
		"popfq\n\t"
		"ret");
#else
	asm volatile(
		"pushfd\n\t"
		"push ebp\n\t"
		"push ebx\n\t"
		"push esi\n\t"
		"push edi\n\t"
		"mov [eax], esp\n\t"
		"mov esp, edx\n\t"
		"pop edi\n\t"
		"pop esi\n\t"
		"pop ebx\n\t"
		"pop ebp\n\t"
		"popfd\n\t"
		"ret");
#endif
}

std::uintptr_t read_cr3()
{
	std::uintptr_t value;
	asm volatile("mov %0, cr3" : "=r"(value));
	return value;
}

void write_cr3(const std::uintptr_t value)
{
	asm volatile("mov cr3, %0" : : "r"(value) : "memory");
}

std::atomic_ref<TaskState> state_of(Task &task)
{
	return std::atomic_ref<TaskState>{task.state};
}

SharedCore &this_core()
{
	return *cpu::current()->tasks;
}

// Where a new task starts (switch_stack returns here on its first turn): run
// its function, then end
[[noreturn]] void task_start()
{
	auto &core = this_core();
	auto &task = *core.current;
	task.function(task.argument);
	task.finished = true;	// ENDED only once the scheduler runs on its own stack again
	switch_stack(&task.esp, core.scheduler_esp);
	for (;;) {	// never resumed
		asm volatile("cli; hlt");
	}
}

// The next ready task after last (round robin, once round the table)
// whose rest is over, nullptr if none. rest_end then: when the first rest
// ends, 0 if no task rests
Task *next_due(SharedCore &core, const std::int64_t now, std::int64_t &rest_end)
{
	rest_end = 0;
	auto *const first = core.tasks.after(core.last);
	auto *task = first;
	while (task != nullptr) {
		if (state_of(*task).load(std::memory_order_acquire) == TaskState::READY) {
			if (task->rests_until <= now || __atomic_load_n(&task->is_woken, __ATOMIC_ACQUIRE) != 0) {
				return task;
			}
			rest_end = rest_end == 0 || task->rests_until < rest_end ? task->rests_until : rest_end;
		}
		task = core.tasks.after(task);
		if (task == first) {
			break;
		}
	}
	return nullptr;
}

// Continue task until it yields or ends (on the scheduler's stack)
void run_task(SharedCore &core, cpu::Cpu &self, Task &task)
{
	core.current = &task;
	core.last = &task;
	task.rests_until = 0;
	__atomic_store_n(&task.is_woken, 0u, __ATOMIC_RELEASE);
	gdt::set_kernel_stack(self.gdt, task.kernel.top);
	write_cr3(task.cr3);
	usermode::swap_return(task.return_esp);
	program::swap_running(task.program);
	threads::swap_running(task.thread);
	usermode::set_thread_data(task.thread_data);
	program_alarm::swap(task.alarm);
	if (task.has_floating_point) {
		fpu::restore(*task.floating_point);
	}
	switch_stack(&core.scheduler_esp, task.esp);
	core.current = nullptr;
	if (task.finished) {
		state_of(task).store(TaskState::ENDED, std::memory_order_release);
	}
}

// Save this task's state and continue the scheduler; back when it is this
// task's turn again (run_task restores the rest)
void switch_out(SharedCore &core)
{
	auto &task = *core.current;
	task.cr3 = read_cr3();
	task.return_esp = usermode::swap_return(0);
	task.program = program::swap_running(nullptr);
	task.thread = threads::swap_running(nullptr);
	task.thread_data = usermode::thread_data();
	task.alarm = program_alarm::swap(program_alarm::NONE);
	fpu::save(*task.floating_point);
	task.has_floating_point = true;
	switch_stack(&task.esp, core.scheduler_esp);
}

// Whether another task than the current one is ready (lock not needed: a
// task added meanwhile gets its turn the next round)
bool has_another_ready(SharedCore &core)
{
	for (auto &task : core.tasks) {
		if (&task != core.current && state_of(task).load(std::memory_order_acquire) == TaskState::READY) {
			return true;
		}
	}
	return false;
}

// Every task rests: the core too, until the first rest ends (halted, woken
// by its timer). An interrupt that ends it well before that (an IPI: a
// system call carried out, ...) is for one of the tasks: all look again.
void nap_until(SharedCore &core, const std::int64_t rest_end, const std::int64_t now)
{
	const auto left = rest_end - now;	// at most LONGEST_REST: 32 bits
	apic::nap(static_cast<std::uint32_t>(left) / static_cast<std::uint32_t>(NANOSECONDS_PER_MICROSECOND) + 1);
	if (rest_end - clock::monotonic() > left / 8) {
		for (auto &task : core.tasks) {
			task.rests_until = 0;
		}
	}
}

// The core of the task that calls it, if it runs on a shared core; nullptr
// on any other core (or in the scheduler)
SharedCore *shared_core_here()
{
	const auto *self = cpu::current();
	if (self == nullptr || self->tasks == nullptr || self->tasks->current == nullptr) {
		return nullptr;
	}
	return self->tasks;
}

// Whether the core stops being shared: asked for, and no task left. Its next
// program is alone on it, with the core's own kernel stack for its system
// calls (usermode::prepare sets that only when it makes the stack)
bool leaves(SharedCore &core, cpu::Cpu &self)
{
	{
		const SpinLock::Hold hold{self.wait_lock};
		if (!self.leaving) {
			return false;
		}
		for (auto &task : core.tasks) {
			const auto state = state_of(task).load(std::memory_order_acquire);
			if (state != TaskState::FREE && state != TaskState::ENDED) {
				return false;
			}
		}
		if (self.kernel_stack.top != 0) {
			gdt::set_kernel_stack(self.gdt, self.kernel_stack.top);
		}
		self.shared = false;
	}
	using namespace std::literals;
	const screen::Line line;
	vga_print("CPU 0x"sv);
	vga_printhex(self.number, 2);
	vga_println(": no longer shared"sv);
	return true;
}

} // namespace qos::tasks::detail

using namespace qos::tasks::detail;

namespace qos::tasks {

QOS_CALL bool prepare_shared(cpu::Cpu &core)
{
	if (core.tasks != nullptr) {
		return true;	// from when it was shared before
	}
	auto *memory = heap::allocate(sizeof(SharedCore));
	if (memory == nullptr) {
		return false;
	}
	core.tasks = new (memory) SharedCore{};
	return true;
}

QOS_CALL void serve_shared(void *argument)
{
	auto &self = *static_cast<cpu::Cpu *>(argument);
	auto &core = *self.tasks;
	core.current = nullptr;
	for (;;) {
		asm volatile("cli" : : : "memory");
		const auto now = clock::monotonic();
		std::int64_t rest_end = 0;
		auto *const task = next_due(core, now, rest_end);
		if (task != nullptr) {
			run_task(core, self, *task);
		} else if (rest_end != 0) {
			nap_until(core, rest_end, now);
		} else if (leaves(core, self)) {
			return;
		} else {
			// nothing to run: until add() or unshare() wakes it (sti takes effect after
			// hlt has begun: a wake that came meanwhile still ends it)
			cpu::halt();
		}
	}
}

QOS_CALL bool add(cpu::Cpu &target, const cpu::WorkFunction function, void *argument)
{
	auto &core = *target.tasks;
	Task *task = nullptr;
	{
		const SpinLock::Hold hold{target.wait_lock};
		for (auto &candidate : core.tasks) {
			if (state_of(candidate).load(std::memory_order_acquire) == TaskState::FREE) {
				task = &candidate;
				break;
			}
		}
		if (task != nullptr) {
			task->state = TaskState::TAKEN;
		}
	}
	if (task == nullptr) {	// all in use: one more (FREE until it is taken, so the scheduler skips it)
		auto *made = core.tasks.make();
		if (made == nullptr) {
			return false;
		}
		made->item.state = TaskState::TAKEN;
		const SpinLock::Hold hold{target.wait_lock};
		core.tasks.append(*made);
		task = &made->item;
	}
	stacks::Stack base{};
	stacks::Stack kernel{};
	if (task->floating_point == nullptr) {
		task->floating_point = fpu::make_state();
	}
	if (task->floating_point == nullptr || !stacks::allocate(BASE_STACK_PAGES, base) || !stacks::allocate(KERNEL_STACK_PAGES, kernel)) {
		if (base.top != 0) {
			stacks::free(base);
		}
		const SpinLock::Hold hold{target.wait_lock};
		state_of(*task).store(TaskState::FREE, std::memory_order_release);
		return false;
	}
	// its first frame, as switch_stack pops it: EDI ESI EBX EBP EFLAGS (64-bit:
	// R15 R14 R13 R12 RBX RBP RFLAGS, so RSP is 16-byte aligned plus the
	// return address at task_start, as the ABI wants), then task_start as the
	// return address (and a return address for it, never used)
#if defined(__x86_64__)
	constexpr std::uint32_t REGISTERS = 6;
#else
	constexpr std::uint32_t REGISTERS = 4;
#endif
	auto *frame = reinterpret_cast<std::uintptr_t *>(base.top) - (REGISTERS + 3);
	for (std::uint32_t i = 0; i < REGISTERS; ++i) {
		frame[i] = 0;
	}
	frame[REGISTERS] = FIRST_EFLAGS;
	frame[REGISTERS + 1] = reinterpret_cast<std::uintptr_t>(&task_start);
	frame[REGISTERS + 2] = 0;
	{
		const SpinLock::Hold hold{target.wait_lock};
		task->function = function;
		task->argument = argument;
		task->base = base;
		task->kernel = kernel;
		task->esp = reinterpret_cast<std::uintptr_t>(frame);
		task->cr3 = read_cr3();	// the kernel's address space (the BSP's now)
		task->return_esp = 0;
		task->program = nullptr;
		task->thread = nullptr;
		task->thread_data = usermode::NO_THREAD_DATA;
		task->alarm = program_alarm::NONE;
		task->has_floating_point = false;
		task->finished = false;
		task->rests_until = 0;
		task->is_woken = 0;
		state_of(*task).store(TaskState::READY, std::memory_order_release);
	}
	apic::send_ipi(target.apic_id, apic::WAKE_VECTOR);	// if it is idle in serve_shared
	return true;
}

QOS_CALL void free_ended()
{
	for (std::uint32_t i = 0; i < cpu::count(); ++i) {
		auto &owner = cpu::get(i);
		if (owner.tasks == nullptr) {
			continue;
		}
		for (auto &task : owner.tasks->tasks) {
			if (state_of(task).load(std::memory_order_acquire) == TaskState::ENDED) {
				stacks::free(task.base);
				stacks::free(task.kernel);
				const SpinLock::Hold hold{owner.wait_lock};
				state_of(task).store(TaskState::FREE, std::memory_order_release);
			}
		}
	}
}

QOS_CALL std::uint32_t count(const cpu::Cpu &target)
{
	std::uint32_t tasks = 0;
	if (target.tasks == nullptr) {
		return 0;
	}
	for (auto &task : target.tasks->tasks) {
		tasks += state_of(task).load(std::memory_order_acquire) != TaskState::FREE ? 1 : 0;
	}
	return tasks;
}

QOS_CALL void yield()
{
	auto *core = shared_core_here();
	if (core != nullptr && has_another_ready(*core)) {
		switch_out(*core);
	}
}

QOS_CALL void prepare(Waiter &waiter)
{
	const auto *self = cpu::current();
	auto *core = shared_core_here();
	waiter.cpu = self != nullptr ? self->number : 0;
	waiter.task = core != nullptr ? core->current : nullptr;
	waiter.woken = false;
}

QOS_CALL void wait(Waiter &waiter)
{
	auto &self = cpu::get(waiter.cpu);
	for (;;) {
		asm volatile("cli" : : : "memory");
		{
			const SpinLock::Hold hold{self.wait_lock};
			if (waiter.woken) {
				return;
			}
			if (waiter.task != nullptr) {
				state_of(*waiter.task).store(TaskState::BLOCKED, std::memory_order_release);
			}
		}
		if (waiter.task != nullptr) {
			switch_out(*self.tasks);	// back once wake() made it READY and its turn came
		} else {
			cpu::halt();	// alone on this core: until an interrupt (wake()'s IPI); sti takes effect after hlt began
		}
	}
}

QOS_CALL bool wait_for(Waiter &waiter, const std::uint32_t microseconds)
{
	auto &self = cpu::get(waiter.cpu);
	const auto deadline = clock::monotonic() + std::int64_t{microseconds} * NANOSECONDS_PER_MICROSECOND;
	for (;;) {
		asm volatile("cli" : : : "memory");
		{
			const SpinLock::Hold hold{self.wait_lock};
			if (waiter.woken) {
				return true;
			}
		}
		const auto left = deadline - clock::monotonic();	// nanoseconds (no 64-bit division in QKernel)
		if (left <= 0) {
			return false;
		}
		// the whole time left (as far as a rest goes): wake() cuts it short
		constexpr std::int64_t LONGEST_NANOSECONDS = std::int64_t{LONGEST_REST} * NANOSECONDS_PER_MICROSECOND;
		rest(left >= LONGEST_NANOSECONDS ? LONGEST_REST
			: static_cast<std::uint32_t>(left) / static_cast<std::uint32_t>(NANOSECONDS_PER_MICROSECOND) + 1);
	}
}

QOS_CALL void wake(Waiter &waiter)
{
	const auto cpu = waiter.cpu;	// the waiter may be gone once woken is set and the lock released
	auto *const task = waiter.task;	// the task stays (a shared core's tasks are never freed)
	auto &core = cpu::get(cpu);
	{
		const SpinLock::Hold hold{core.wait_lock};
		waiter.woken = true;
		if (task != nullptr && state_of(*task).load(std::memory_order_acquire) == TaskState::BLOCKED) {
			state_of(*task).store(TaskState::READY, std::memory_order_release);
		} else if (task != nullptr) {
			__atomic_store_n(&task->is_woken, 1u, __ATOMIC_RELEASE);	// resting in wait_for: not until the rest's end
		}
	}
	apic::send_ipi(core.apic_id, apic::WAKE_VECTOR);	// a halted core (shared or not) looks again
}

QOS_CALL void rest(const std::uint32_t microseconds)
{
	auto *core = shared_core_here();
	if (core == nullptr || !has_another_ready(*core)) {
		apic::nap(microseconds);	// alone (or not shared): halted
		return;
	}
	core->current->rests_until = clock::monotonic()
		+ std::int64_t{microseconds < LONGEST_REST ? microseconds : LONGEST_REST} * NANOSECONDS_PER_MICROSECOND;
	switch_out(*core);
}

} // namespace qos::tasks
