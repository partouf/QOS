// Starting the other processors (see qos/kernel/smp.h, Docs/SMP.md)
#include "qos/kernel/smp.h"
#include "qos/kernel/acpi.h"
#include "qos/kernel/apic.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/pit.h"
#include "qos/kernel/stacks.h"
#include "qos/memory.h"
#include "qos/vga.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

extern "C" const char ap_start_code[];		// qkernel.asm: Src/Root/ap_start.asm
extern "C" const char ap_start_code_end[];

// Internal to this file
namespace qos::smp::detail {

constexpr std::uintptr_t TRAMPOLINE = 0x8000;	// where the APs start: STARTUP vector 0x08
constexpr std::uint8_t STARTUP_VECTOR = TRAMPOLINE >> 12;
constexpr std::uintptr_t BLOCK = 0x8F00;		// the parameter block (ap_start.asm: BLOCK)
constexpr std::uint32_t AP_STACK_PAGES = 4;

// What the trampoline reads (ap_start.asm: BLOCK_*), filled in by the BSP
// before each wake-up
struct [[gnu::packed]] ApStartBlock {
	std::uint16_t gdtr_limit;	// sgdt's layout: limit, then base
	std::uint32_t gdtr_base;
	std::uint16_t unused;
	std::uint32_t cr3;
	std::uint32_t stack_top;
	std::uint32_t cpu;
	std::uint32_t entry;		// ap_main
	std::uint32_t progress;		// written by the AP: 1 real mode, 2 protected mode, 3 paging, 4 ap_main
};
static_assert(offsetof(ApStartBlock, gdtr_limit) == 0 && offsetof(ApStartBlock, gdtr_base) == 2
	&& offsetof(ApStartBlock, cr3) == 8 && offsetof(ApStartBlock, stack_top) == 12
	&& offsetof(ApStartBlock, cpu) == 16 && offsetof(ApStartBlock, entry) == 20
	&& offsetof(ApStartBlock, progress) == 24);

// PIT counts (1193182 Hz) for the waits of the startup sequence
constexpr std::uint16_t PIT_10_MS = 11932;
constexpr std::uint16_t PIT_200_US = 239;
constexpr std::uint32_t ARRIVAL_WAITS = 10;	// 10 x 10 ms for an AP to reach ap_main
constexpr std::uint32_t PIT_POLL_LIMIT = 100000000;

// Set by each AP in ap_main (volatile: another processor writes it)
volatile bool cpu_started[MAX_CPUS];
std::uint32_t enabled_processors;

void wait_pit(const std::uint16_t count)
{
	pit::start_countdown(count);
	for (std::uint32_t i = 0; i < PIT_POLL_LIMIT && !pit::countdown_done(); ++i) {
	}
}

ApStartBlock &block()
{
	return *reinterpret_cast<ApStartBlock *>(BLOCK);
}

// Where an AP arrives in C++, on its own stack, with interrupts off. For
// now it reports itself and halts (Docs/SMP.md, milestone 1).
[[noreturn]] QOS_CALL void ap_main(const std::uint32_t cpu)
{
	cpu_started[cpu] = true;
	for (;;) {
		asm volatile("cli; hlt");
	}
}

// Wake the processor with this APIC ID as CPU number cpu; whether it reached ap_main
bool start_processor(const std::uint32_t cpu, const std::uint8_t apic_id)
{
	stacks::Stack stack;
	if (!stacks::allocate(AP_STACK_PAGES, stack)) {
		return false;
	}
	auto &parameters = block();
	parameters.stack_top = stack.top;
	parameters.cpu = cpu;
	parameters.entry = reinterpret_cast<std::uintptr_t>(&ap_main);
	parameters.progress = 0;

	apic::send_init(apic_id);
	wait_pit(PIT_10_MS);
	apic::send_startup(apic_id, STARTUP_VECTOR);
	wait_pit(PIT_200_US);
	if (!cpu_started[cpu] && parameters.progress == 0) {
		apic::send_startup(apic_id, STARTUP_VECTOR);	// the specification sends it twice
	}
	for (std::uint32_t i = 0; i < ARRIVAL_WAITS && !cpu_started[cpu]; ++i) {
		wait_pit(PIT_10_MS);
	}
	return cpu_started[cpu];
}

} // namespace qos::smp::detail

using namespace qos::smp::detail;

namespace qos::smp {

QOS_CALL void start_application_processors()
{
	using namespace std::literals;
	const auto &madt = apic::madt();
	const auto bsp_apic_id = apic::info().lapic_id;
	memcpy(reinterpret_cast<void *>(TRAMPOLINE), ap_start_code, static_cast<std::size_t>(ap_start_code_end - ap_start_code));
	auto &parameters = block();
	asm volatile("sgdt %0" : "=m"(parameters) : : "memory");	// limit and base, as LGDT wants them
	parameters.cr3 = paging::read_cr3();

	std::uint32_t cpu = 1;	// the BSP is CPU 0
	enabled_processors = 0;
	for (std::uint32_t i = 0; i < madt.processor_count && i < acpi::MAX_PROCESSORS; ++i) {
		const auto &processor = madt.processors[i];
		if (!processor.enabled) {
			continue;
		}
		++enabled_processors;
		if (processor.apic_id == bsp_apic_id) {
			cpu_started[0] = true;
			continue;
		}
		if (cpu == MAX_CPUS) {
			continue;
		}
		if (!start_processor(cpu, processor.apic_id)) {
			vga_print("CPU 0x"sv);
			vga_printhex(cpu, 2);
			vga_print(" (APIC 0x"sv);
			vga_printhex(processor.apic_id, 2);
			vga_print("): didn't start, got to step 0x"sv);
			vga_printhex(parameters.progress, 2);
			vga_putchar('\n');
		}
		++cpu;
	}
	if (enabled_processors == 0) {
		enabled_processors = 1;	// a MADT without processors: there is still this one
		cpu_started[0] = true;
	}
}

QOS_CALL std::uint32_t processor_count()
{
	return enabled_processors;
}

QOS_CALL std::uint32_t started_count()
{
	std::uint32_t count = 0;
	for (const bool started : cpu_started) {
		count += started ? 1 : 0;
	}
	return count;
}

QOS_CALL void print_status()
{
	using namespace std::literals;
	vga_print("CPUs: 0x"sv);
	vga_printhex(started_count(), 2);
	vga_print(" of 0x"sv);
	vga_printhex(processor_count(), 2);
	vga_println(" started"sv);
}

} // namespace qos::smp
