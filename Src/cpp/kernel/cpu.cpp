// Which processor runs this code (see qos/kernel/cpu.h, Docs/SMP.md)
#include "qos/kernel/cpu.h"
#include "qos/kernel/apic.h"
#include "qos/kernel/screen.h"
#include "qos/vga.h"

#include <atomic>
#include <cstdint>
#include <string_view>

// Internal to this file
namespace qos::cpu::detail {

constexpr std::uint32_t APIC_ID_SHIFT = 24;	// LAPIC_ID: the ID in bits 24-31
constexpr std::uint32_t EFLAGS_IF = 1u << 9;

Cpu cpus[MAX_CPUS];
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

std::atomic_ref<WorkState> work_state(Cpu &core)
{
	return std::atomic_ref<WorkState>{core.work_state};
}

} // namespace qos::cpu::detail

using namespace qos::cpu::detail;

namespace qos::cpu {

QOS_CALL Cpu *add(const std::uint8_t apic_id, const std::uintptr_t stack_top, const State state)
{
	if (used == MAX_CPUS) {
		return nullptr;
	}
	auto &entry = cpus[used];
	entry.number = used;
	entry.apic_id = apic_id;
	entry.stack_top = stack_top;
	entry.state = state;
	++used;
	return &entry;
}

QOS_CALL Cpu *current()
{
	const auto apic_id = static_cast<std::uint8_t>(apic::lapic_read(apic::LAPIC_ID) >> APIC_ID_SHIFT);
	for (std::uint32_t i = 0; i < used; ++i) {
		if (cpus[i].apic_id == apic_id) {
			return &cpus[i];
		}
	}
	return nullptr;
}

QOS_CALL std::uint32_t count()
{
	return used;
}

QOS_CALL Cpu &get(const std::uint32_t number)
{
	return cpus[number];
}

QOS_CALL Cpu *claim_idle()
{
	for (std::uint32_t i = 1; i < used; ++i) {	// 0 is the BSP: never work
		auto expected = WorkState::IDLE;
		if (cpus[i].state == State::RUNNING
			&& work_state(cpus[i]).compare_exchange_strong(expected, WorkState::CLAIMED, std::memory_order_acquire)) {
			return &cpus[i];
		}
	}
	return nullptr;
}

QOS_CALL std::uint32_t ap_count()
{
	std::uint32_t count = 0;
	for (std::uint32_t i = 1; i < used; ++i) {
		count += cpus[i].state == State::RUNNING ? 1 : 0;
	}
	return count;
}

QOS_CALL Cpu *claim_idle_waiting()
{
	if (ap_count() == 0) {
		return nullptr;
	}
	std::uint32_t flags;
	asm volatile("pushfd; pop %0" : "=r"(flags));
	Cpu *core;
	for (;;) {
		asm volatile("cli" : : : "memory");
		core = claim_idle();
		if (core != nullptr) {
			break;
		}
		// sti takes effect after the next instruction: the IPI of an AP
		// that became free after the claim above still wakes hlt
		asm volatile("sti; hlt" : : : "memory");
	}
	if ((flags & EFLAGS_IF) != 0) {
		asm volatile("sti" : : : "memory");
	}
	return core;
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
			apic::send_ipi(cpus[0].apic_id, apic::WAKE_VECTOR);	// the BSP may wait for a free AP (claim_idle_waiting)
			continue;
		}
		// sti takes effect after the next instruction: an IPI that came
		// after the check above still wakes hlt
		asm volatile("sti; hlt" : : : "memory");
	}
}

QOS_CALL void print_table()
{
	using namespace std::literals;
	for (std::uint32_t i = 0; i < used; ++i) {
		const auto &entry = cpus[i];
		const screen::Line line;
		vga_print("CPU 0x"sv);
		vga_printhex(entry.number, 2);
		vga_print(": APIC 0x"sv);
		vga_printhex(entry.apic_id, 2);
		vga_print(", stack top 0x"sv);
		vga_printhex(entry.stack_top, 8);
		vga_print(", "sv);
		vga_println(state_name(entry.state));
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
