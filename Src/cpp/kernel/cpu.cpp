// Which processor runs this code (see qos/kernel/cpu.h, Docs/SMP.md)
#include "qos/kernel/cpu.h"
#include "qos/kernel/apic.h"
#include "qos/kernel/screen.h"
#include "qos/vga.h"

#include <cstdint>
#include <string_view>

// Internal to this file
namespace qos::cpu::detail {

constexpr std::uint32_t APIC_ID_SHIFT = 24;	// LAPIC_ID: the ID in bits 24-31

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
