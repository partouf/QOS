// Which processor runs this code (see qos/kernel/cpu.h, Docs/SMP.md)
#include "qos/kernel/cpu.h"
#include "qos/kernel/apic.h"
#include "qos/kernel/atomic64.h"
#include "qos/kernel/heap.h"
#include "qos/kernel/screen.h"
#include "qos/kernel/tasks.h"
#include "qos/spinlock.h"
#include "qos/vga.h"

#include <atomic>
#include <cstdint>
#include <new>
#include <string_view>

namespace qos::cpu::detail {

constexpr std::uint32_t EFLAGS_IF = 1u << 9;

constinit Cpu boot_cpu{};			// there before the heap is
constinit Cpu *cpus[APIC_IDS] = {&boot_cpu};	// by number
std::uint32_t used;

std::string_view state_name(const State state)
{
	using namespace std::literals;
	switch (state) {
	case State::STARTING:
		return "starting"sv;
	case State::RUNNING:
		return "running"sv;
	case State::WRONG_ENTRY:
		return "arrived, but its APIC ID isn't the MADT's"sv;
	case State::NOT_STARTED:
		return "didn't start"sv;
	}
	return "?"sv;
}

// ", P-core", ", E-core" or nothing for a processor with one kind of core
std::string_view core_type_name(const topology::CoreType type)
{
	using namespace std::literals;
	switch (type) {
	case topology::CoreType::ONE_KIND:
		return ""sv;
	case topology::CoreType::PERFORMANCE:
		return ", P-core"sv;
	case topology::CoreType::EFFICIENCY:
		return ", E-core"sv;
	case topology::CoreType::OTHER:
		return ", core type unknown"sv;
	}
	return ""sv;
}

// run_on_all: one call at a time
constexpr std::uint32_t CALL_WAIT_POLLS = 200000000;	// pauses: well over a second
SpinLock call_lock;
WorkFunction call_function;
void *call_argument;
std::uint32_t call_remaining;	// cores yet to run it (atomically)

// Whether core may run a program with that sharing
bool fits(const Cpu &core, const ::programs::Sharing sharing)
{
	switch (sharing) {
	case ::programs::Sharing::OWN_CORE:
		return !core.shared;
	case ::programs::Sharing::ALLOWED:
		return true;
	case ::programs::Sharing::ONLY:
		return core.shared;
	}
	return false;
}

std::atomic_ref<WorkState> work_state(Cpu &core)
{
	return std::atomic_ref<WorkState>{core.work_state};
}

} // namespace qos::cpu::detail

using namespace qos::cpu::detail;

namespace qos::cpu {

QOS_CALL Cpu *add(const std::uint8_t apic_id, const std::uintptr_t stack_top, const State state)
{
	if (used == APIC_IDS) {
		return nullptr;
	}
	for (std::uint32_t i = 0; i < used; ++i) {
		if (cpus[i]->apic_id == apic_id) {
			return nullptr;
		}
	}
	if (used != 0) {
		auto *memory = heap::allocate(sizeof(Cpu));
		if (memory == nullptr) {
			return nullptr;
		}
		cpus[used] = new (memory) Cpu{};
		gdt::prepare(cpus[used]->gdt, used);	// the boot processor's is in use already (kernel_main)
	}
	auto &entry = *cpus[used];
	entry.number = used;
	entry.apic_id = apic_id;
	entry.stack_top = stack_top;
	entry.state = state;
	++used;
	return &entry;
}

QOS_CALL Cpu *current()
{
	const auto number = gdt::processor_number();
	return number < used ? cpus[number] : nullptr;
}

QOS_CALL Cpu &here()
{
	auto *self = current();
	return self != nullptr ? *self : boot_cpu;
}

QOS_CALL std::uint32_t count()
{
	return used;
}

QOS_CALL Cpu &get(const std::uint32_t number)
{
	return *cpus[number];
}

QOS_CALL Cpu *claim_idle(const ::programs::Sharing sharing)
{
	if (sharing == ::programs::Sharing::ONLY) {
		return nullptr;	// shared cores take programs as tasks (qos::tasks::add), never claimed
	}
	for (std::uint32_t i = 1; i < used; ++i) {
		if (claim(*cpus[i])) {
			return cpus[i];
		}
	}
	return nullptr;
}

QOS_CALL bool claim(Cpu &core)
{
	auto expected = WorkState::IDLE;
	return core.number != 0	// the BSP: never work
		&& core.state == State::RUNNING && !core.shared
		&& work_state(core).compare_exchange_strong(expected, WorkState::CLAIMED, std::memory_order_acquire);
}

QOS_CALL bool could_take(const ::programs::Sharing sharing)
{
	for (std::uint32_t i = 1; i < used; ++i) {
		if (cpus[i]->state == State::RUNNING && fits(*cpus[i], sharing)) {
			return true;
		}
	}
	return false;
}

QOS_CALL std::uint32_t ap_count()
{
	std::uint32_t count = 0;
	for (std::uint32_t i = 1; i < used; ++i) {
		count += cpus[i]->state == State::RUNNING ? 1 : 0;
	}
	return count;
}

QOS_CALL void run_on(Cpu &core, const WorkFunction function, void *argument)
{
	core.work = function;
	core.work_argument = argument;
	work_state(core).store(WorkState::ASSIGNED, std::memory_order_release);
	apic::send_ipi(core.apic_id, apic::WAKE_VECTOR);
}

QOS_CALL void release(Cpu &core)
{
	work_state(core).store(WorkState::IDLE, std::memory_order_release);
}

QOS_CALL void serve(Cpu &self)
{
	for (;;) {
		asm volatile("cli" : : : "memory");
		if (work_state(self).load(std::memory_order_acquire) == WorkState::ASSIGNED) {
			self.work(self.work_argument);
			work_state(self).store(WorkState::IDLE, std::memory_order_release);	// free for the next
			apic::send_ipi(cpus[0]->apic_id, apic::WAKE_VECTOR);	// the BSP may wait for a free AP (claim_idle_waiting)
			continue;
		}
		// sti takes effect after the next instruction: an IPI that came
		// after the check above still wakes hlt
		halt();
	}
}

QOS_CALL std::uint32_t run_on_all(const WorkFunction function, void *argument)
{
	std::uintptr_t flags;
	asm volatile("pushf; pop %0" : "=r"(flags));
	// the lock taken with interrupts off, but waited for with them on: a
	// caller waiting with them off couldn't take the other caller's IPI
	for (;;) {
		asm volatile("cli" : : : "memory");
		if (call_lock.try_lock()) {
			break;
		}
		asm volatile("sti; pause" : : : "memory");
	}
	const auto *self = current();
	call_function = function;
	call_argument = argument;
	std::uint32_t others = 0;
	for (std::uint32_t i = 0; i < used; ++i) {
		others += cpus[i] != self && self != nullptr && cpus[i]->state == State::RUNNING ? 1 : 0;
	}
	std::atomic_ref<std::uint32_t> remaining{call_remaining};
	remaining.store(others, std::memory_order_release);
	for (std::uint32_t i = 0; i < used && self != nullptr; ++i) {
		if (cpus[i] != self && cpus[i]->state == State::RUNNING) {
			apic::send_ipi(cpus[i]->apic_id, apic::CALL_VECTOR);
		}
	}
	function(argument);
	for (std::uint32_t polls = 0; remaining.load(std::memory_order_acquire) != 0 && polls < CALL_WAIT_POLLS; ++polls) {
		asm volatile("pause" : : : "memory");
	}
	const auto missing = remaining.load(std::memory_order_acquire);
	call_lock.unlock();
	if ((flags & EFLAGS_IF) != 0) {
		asm volatile("sti" : : : "memory");
	}
	return 1 + others - missing;
}

QOS_CALL void handle_call()
{
	call_function(call_argument);
	std::atomic_ref<std::uint32_t>{call_remaining}.fetch_sub(1, std::memory_order_acq_rel);
	apic::eoi();
}

QOS_CALL bool share(const std::uint32_t cpu)
{
	using namespace std::literals;
	if (cpu == 0 || cpu >= used || cpus[cpu]->state != State::RUNNING) {
		return false;
	}
	{
		const SpinLock::Hold hold{cpus[cpu]->wait_lock};
		if (cpus[cpu]->shared) {
			const bool was_leaving = cpus[cpu]->leaving;
			cpus[cpu]->leaving = false;
			return was_leaving;
		}
	}
	auto expected = WorkState::IDLE;
	if (!work_state(*cpus[cpu]).compare_exchange_strong(expected, WorkState::CLAIMED, std::memory_order_acquire)) {
		return false;	// busy
	}
	if (!tasks::prepare_shared(*cpus[cpu])) {
		release(*cpus[cpu]);
		return false;
	}
	cpus[cpu]->leaving = false;
	cpus[cpu]->shared = true;
	run_on(*cpus[cpu], tasks::serve_shared, cpus[cpu]);
	const screen::Line line;
	vga_print("CPU 0x"sv);
	vga_printhex(cpu, 2);
	vga_println(": shared"sv);
	return true;
}

QOS_CALL bool unshare(const std::uint32_t cpu)
{
	if (!is_shared(cpu)) {
		return false;
	}
	bool stays_one = false;
	for (std::uint32_t i = 1; i < used; ++i) {
		stays_one = stays_one || (i != cpu && takes_tasks(*cpus[i]));
	}
	if (!stays_one) {
		return false;
	}
	{
		const SpinLock::Hold hold{cpus[cpu]->wait_lock};
		cpus[cpu]->leaving = true;
	}
	apic::send_ipi(cpus[cpu]->apic_id, apic::WAKE_VECTOR);	// idle in serve_shared: it looks
	return true;
}

QOS_CALL bool is_leaving(const std::uint32_t cpu)
{
	return is_shared(cpu) && cpus[cpu]->leaving;
}

QOS_CALL bool takes_tasks(const Cpu &core)
{
	return core.shared && !core.leaving;
}

QOS_CALL std::uint64_t read_tsc()
{
	std::uint32_t low, high;
	asm volatile("rdtsc" : "=a"(low), "=d"(high));
	return std::uint64_t{high} << 32 | low;
}

QOS_CALL void halt()
{
	const auto start = read_tsc();
	auto *self = current();
	if (self != nullptr) {
		atomic64::store(self->halted_since, start);
	}
	asm volatile("sti; hlt; cli" : : : "memory");
	if (self != nullptr) {
		atomic64::store(self->halted_cycles, atomic64::load(self->halted_cycles) + (read_tsc() - start));
		atomic64::store(self->halted_since, std::uint64_t{0});
	}
}

QOS_CALL std::uint64_t halted_cycles_now(const std::uint32_t cpu)
{
	if (cpu >= used) {
		return 0;
	}
	const auto &core = *cpus[cpu];
	for (;;) {
		const auto since = atomic64::load(core.halted_since);
		const auto halted = atomic64::load(core.halted_cycles);
		if (atomic64::load(core.halted_since) != since) {
			continue;	// it woke or halted just then
		}
		const auto now = read_tsc();
		return since != 0 && now > since ? halted + (now - since) : halted;
	}
}

QOS_CALL std::uint64_t halted_cycles(const std::uint32_t cpu)
{
	return cpu < used ? atomic64::load(cpus[cpu]->halted_cycles) : 0;
}

QOS_CALL bool is_shared(const std::uint32_t cpu)
{
	return cpu < used && cpus[cpu]->shared;
}

QOS_CALL void print_table()
{
	using namespace std::literals;
	for (std::uint32_t i = 0; i < used; ++i) {
		const auto &entry = *cpus[i];
		const screen::Line line;
		vga_print("CPU 0x"sv);
		vga_printhex(entry.number, 2);
		vga_print(": APIC 0x"sv);
		vga_printhex(entry.apic_id, 2);
		vga_print(", stack top 0x"sv);
		vga_printhex(entry.stack_top, 8);
		vga_print(", "sv);
		vga_print(state_name(entry.state));
		if (entry.state == State::RUNNING) {
			vga_print(", core 0x"sv);
			vga_printhex(entry.place.core_id(), 2);
			vga_print(" thread 0x"sv);
			vga_printhex(entry.place.thread(), 2);
			vga_print(core_type_name(entry.place.core_type));
		}
		vga_putchar('\n');
	}
}

QOS_CALL void print_current()
{
	using namespace std::literals;
	const auto *self = current();
	if (self != nullptr) {
		vga_print("  CPU "sv);
		vga_printhex(self->number, 2);
	}
}

} // namespace qos::cpu
