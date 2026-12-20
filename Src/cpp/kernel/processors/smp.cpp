// Starting the other processors (see qos/kernel/smp.h, Docs/SMP.md)
#include "qos/kernel/smp.h"
#include "qos/kernel/forwarded_calls.h"
#include "qos/kernel/acpi.h"
#include "qos/kernel/apic.h"
#include "qos/kernel/cpu.h"
#include "qos/kernel/fpu.h"
#include "qos/kernel/gdt.h"
#include "qos/kernel/paging.h"
#include "qos/memory.h"
#include "qos/kernel/screen.h"
#include "qos/kernel/pit.h"
#include "qos/kernel/stacks.h"
#include "qos/kernel/topology.h"
#include "qos/kernel/usermode.h"
#include "qos/idt.h"
#include "qos/memory.h"
#include "qos/vga.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

extern "C" const char ap_start_code[];		// qkernel.asm: Src/Root/ap_start.asm
extern "C" const char ap_start_code_end[];

namespace qos::smp::detail {

constexpr std::uintptr_t TRAMPOLINE = 0x8000;	// where the APs start: STARTUP vector 0x08
constexpr std::uint8_t STARTUP_VECTOR = TRAMPOLINE >> 12;
constexpr std::uintptr_t BLOCK = 0x8F00;		// the parameter block (ap_start.asm: BLOCK)
constexpr std::uint32_t AP_STACK_PAGES = 4;
constexpr std::uintptr_t BSP_STACK_TOP = low_memory(0x9FC00);	// qkernel.asm: KERNEL_STACK_TOP

// What the trampoline reads (ap_start.asm: BLOCK_*), filled in by the BSP
// before each wake-up
struct [[gnu::packed]] ApStartBlock {
	std::uint16_t gdtr_limit;	// sgdt's layout: limit, then base
	std::uint32_t gdtr_base;
	std::uint16_t unused;
	std::uint32_t cr3;
	std::uint32_t stack_top;	// (64-bit: sign-extended, the kernel area in the top 2GB)
	std::uint32_t cpu;
	std::uint32_t entry;		// ap_main (64-bit: sign-extended, the top 2GB)
	std::uint32_t progress;		// written by the AP: 1 real mode, 2 protected mode, 3 paging, 4 ap_main
	std::uint32_t cr4;		// ORed into CR4 before paging: paging::cr4_bits() (PAE)
	std::uint32_t efer;		// ORed into EFER before paging, if not 0: paging::efer_bits() (NXE)
};
static_assert(offsetof(ApStartBlock, gdtr_limit) == 0 && offsetof(ApStartBlock, gdtr_base) == 2
	&& offsetof(ApStartBlock, cr3) == 8 && offsetof(ApStartBlock, stack_top) == 12
	&& offsetof(ApStartBlock, cpu) == 16 && offsetof(ApStartBlock, entry) == 20
	&& offsetof(ApStartBlock, progress) == 24 && offsetof(ApStartBlock, cr4) == 28
	&& offsetof(ApStartBlock, efer) == 32);

// PIT counts (1193182 Hz) for the waits of the startup sequence
constexpr std::uint16_t PIT_10_MS = 11932;
constexpr std::uint16_t PIT_200_US = 239;
constexpr std::uint32_t ARRIVAL_WAITS = 10;	// 10 x 10 ms for an AP to reach ap_main
constexpr std::uint32_t PIT_POLL_LIMIT = 100000000;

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

// Where an AP arrives in C++, on its own stack, with interrupts off: it
// takes the kernel's IDT (exceptions are reported, with its CPU number) and
// its own TSS, switches its local APIC on and checks that the entry is
// its own (the APIC ID); then it waits for work (cpu::serve), or halts if it doesn't
// know who it is.
[[noreturn]] QOS_CALL void ap_main(const std::uint32_t number)
{
	idt::load();
	auto &entry = cpu::get(number);
	gdt::load(entry.gdt);	// until here the boot processor's
#if defined(__x86_64__)
	syscall::prepare_core(reinterpret_cast<std::uintptr_t>(&entry.gdt.tss));
#endif
	apic::enable();
	fpu::init();
	paging::init_attributes();
	constexpr std::uint32_t APIC_ID_SHIFT = 24;	// LAPIC_ID: the ID in bits 24-31
	if (apic::lapic_read(apic::LAPIC_ID) >> APIC_ID_SHIFT != entry.apic_id) {
		entry.state = cpu::State::WRONG_ENTRY;
		for (;;) {
			asm volatile("cli; hlt");
		}
	}
	entry.place = topology::read();
	asm volatile("" : : : "memory");	// the place is written before the BSP sees it running
	entry.state = cpu::State::RUNNING;
	cpu::serve(entry);
}

bool has_arrived(const cpu::Cpu &entry)
{
	return entry.state != cpu::State::STARTING;
}

// Wake the processor with this APIC ID as the next CPU; whether it reached
// ap_main (its entry says whether it found itself there)
bool start_processor(const std::uint8_t apic_id)
{
	stacks::Stack stack;
	if (!stacks::allocate(AP_STACK_PAGES, stack)) {
		return false;
	}
	auto *entry = cpu::add(apic_id, stack.top, cpu::State::STARTING);
	if (entry == nullptr) {
		stacks::free(stack);
		return false;
	}
	auto &parameters = block();
	parameters.stack_top = static_cast<std::uint32_t>(stack.top);
	parameters.cpu = entry->number;
	parameters.entry = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&ap_main));
	parameters.progress = 0;

	apic::send_init(apic_id);
	wait_pit(PIT_10_MS);
	apic::send_startup(apic_id, STARTUP_VECTOR);
	wait_pit(PIT_200_US);
	if (!has_arrived(*entry) && parameters.progress == 0) {
		apic::send_startup(apic_id, STARTUP_VECTOR);	// the specification sends it twice
	}
	for (std::uint32_t i = 0; i < ARRIVAL_WAITS && !has_arrived(*entry); ++i) {
		wait_pit(PIT_10_MS);
	}
	if (!has_arrived(*entry)) {
		entry->state = cpu::State::NOT_STARTED;	// keeps its stack: it may still arrive and use it
		return false;
	}
	return true;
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
	// SGDT writes 6 bytes in 32-bit code, 10 in 64-bit code: through a copy,
	// so it never spills into the block's next fields. The trampoline loads
	// it with paging off: its physical address (the boot processor's, in
	// QKernel's .bss: cpu.cpp), below 4GB.
	struct [[gnu::packed]] {
		std::uint16_t limit;
		std::uintptr_t base;
	} gdtr;
	asm volatile("sgdt %0" : "=m"(gdtr));
	parameters.gdtr_limit = gdtr.limit;
	parameters.gdtr_base = static_cast<std::uint32_t>(gdtr.base - paging::KERNEL_BASE);
	parameters.cr3 = paging::read_cr3();
	parameters.cr4 = paging::cr4_bits();
	parameters.efer = paging::efer_bits();
	cpu::add(bsp_apic_id, BSP_STACK_TOP, cpu::State::RUNNING)->place = topology::read();	// CPU 0, this one
	idt::set_exception_hooks({screen::take_for_exception, cpu::print_current, screen::release_after_exception,
		usermode::end_faulting});

	enabled_processors = 0;
	for (std::uint32_t i = 0; i < madt.processor_count && i < acpi::MAX_PROCESSORS; ++i) {
		const auto &processor = madt.processors[i];
		if (!processor.enabled) {
			continue;
		}
		++enabled_processors;
		if (processor.apic_id == bsp_apic_id) {
			continue;
		}
		if (!start_processor(processor.apic_id)) {
			const screen::Line line;
			vga_print("APIC 0x"sv);
			vga_printhex(processor.apic_id, 2);
			vga_print(": didn't start, got to step 0x"sv);
			vga_printhex(parameters.progress, 2);
			vga_putchar('\n');
		}
	}
	if (enabled_processors == 0) {
		enabled_processors = 1;	// a MADT without processors: there is still this one
	}
}

QOS_CALL std::uint32_t processor_count()
{
	return enabled_processors;
}

QOS_CALL std::uint32_t started_count()
{
	std::uint32_t count = 0;
	for (std::uint32_t i = 0; i < cpu::count(); ++i) {
		count += cpu::get(i).state == cpu::State::RUNNING ? 1 : 0;
	}
	return count;
}

QOS_CALL void print_status()
{
	using namespace std::literals;
	const screen::Line line;
	vga_print("CPUs: 0x"sv);
	vga_printhex(started_count(), 2);
	vga_print(" of 0x"sv);
	vga_printhex(processor_count(), 2);
	vga_println(" started"sv);
	cpu::print_table();
}

} // namespace qos::smp
