// QKernel main, called by qkernel.asm with the BootInfo from stage 2: the
// setup in order; installing the modules and the boot lines are in detail/
#include "detail/boot_report.h"
#include "detail/module_installation.h"

#include "qos/qos.h"
#include "qos/kernel/device_interrupts.h"
#include "qos/kernel/forwarded_calls.h"
#include "qos/kernel/acpi.h"
#include "qos/kernel/apic.h"
#include "qos/kernel/keyboard.h"
#include "qos/kernel/screen.h"
#include "qos/kernel/serial_port.h"
#include "qos/kernel/smp.h"
#include "qos/abi/boot_info.h"
#include "qos/kernel/clock.h"
#include "qos/kernel/cpu.h"
#include "qos/kernel/fpu.h"
#include "qos/kernel/debug.h"
#include "qos/kernel/modules.h"
#include "qos/kernel/programs.h"
#include "qos/kernel/events.h"
#include "qos/kernel/frames.h"
#include "qos/kernel/gdt.h"
#include "qos/kernel/irq.h"
#include "qos/kernel/pic.h"
#include "qos/idt.h"
#include "qos/kernel/kernel_layout.h"
#include "qos/modules/startup.h"
#include "qos/kernel/heap.h"
#include "qos/kernel/device_memory.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/randomness.h"
#include "qos/kernel/signatures.h"
#include "qos/kernel/symbols.h"
#include "qos/kernel/threads.h"
#include "qos/kernel/writable_code.h"
#include "qos/abi/syscall.h"
#include "qos/uart.h"
#include "qos/vga.h"

#include <cstdint>
#include <span>
#include <string_view>

using namespace std::literals;

namespace qos::kernel::detail {

constexpr std::uint32_t TIMER_HZ = 100;
static_assert(TIMER_HZ == 100, "the boot line says 100 Hz");

qos::BootInfo boot_info;	// own copy: stage 2's memory may be reused
qos::module_api::Environment module_environment;	// what modules' init() gets

// The boot disk in memory (memdisk), mapped at RAM_DISK_START for the
// module fs; nullptr for a real disk, or one too big for the window
std::uint8_t *map_ram_disk(const qos::BootInfo &info)
{
	constexpr std::uint32_t SECTOR = 512;
	const std::uint32_t in_page = info.ram_disk_address & (qos::paging::PAGE_SIZE - 1);	// memdisk doesn't promise a page
	const std::uint64_t size = in_page + std::uint64_t{info.ram_disk_sectors} * SECTOR;
	if (info.ram_disk_sectors == 0 || size > qos::paging::RAM_DISK_END - qos::paging::RAM_DISK_START) {
		return nullptr;
	}
	const std::uintptr_t first_frame = info.ram_disk_address - in_page;
	for (std::uint64_t offset = 0; offset < size; offset += qos::paging::PAGE_SIZE) {
		if (!qos::paging::map(qos::paging::RAM_DISK_START + offset, qos::frames::frame_at(first_frame + offset),
				qos::paging::WRITABLE | qos::paging::NO_EXECUTE)) {
			return nullptr;
		}
	}
	return reinterpret_cast<std::uint8_t *>(qos::paging::RAM_DISK_START + in_page);
}

// The boot sequence: the module startup's export startup::run() (a direct
// ring 0 call), if a module exports it
void run_startup()
{
	const auto run = qos::symbols::find_export<startup::run>();
	if (run == nullptr) {
		vga_println("No startup::run (mods/startup): no programs to run"sv);
		return;
	}
	run();
}

} // namespace qos::kernel::detail

namespace qos::kernel {

// C linkage (qkernel.asm calls it), in the namespace for its detail:: names
QOS_C_CALL void kernel_main(const qos::BootInfo *info)
{
	if (info == nullptr || info->magic != qos::BootInfo::MAGIC) {
		return;		// nothing sensible to do without it
	}
	detail::boot_info = *info;

	// continue the screen where stage 2 stopped
	vga_cursor = detail::boot_info.vga_cursor;
	vga_attr = detail::boot_info.vga_attr;
	qos::uart::init();	// the screen output also goes to COM1 again
	qos::serial_port::init();	// through a buffer, under the port's own lock

	qos::gdt::prepare(qos::cpu::get(0).gdt, 0);
	qos::gdt::load(qos::cpu::get(0).gdt);
#if defined(__x86_64__)
	qos::syscall::prepare_core(reinterpret_cast<std::uintptr_t>(&qos::cpu::get(0).gdt.tss));
#endif
	qos::idt::init();
	qos::writable_code::init();
	qos::fpu::init();
	qos::pic::init();	// IRQs to 0x20-0x2F, all masked (Docs/APIC.md, milestone 2)
	qos::irq::init();
	qos::syscall::init();
	qos::symbols::init();
	qos::paging::init();
	qos::paging::init_attributes();
	qos::frames::init(detail::boot_info);
	qos::device_memory::init(detail::boot_info);
	qos::frames::init_high(detail::boot_info);
	detail::module_environment = qos::module_api::Environment{detail::boot_info.files, detail::boot_info.file_count, &qos::serial_port::lock(),
		detail::map_ram_disk(detail::boot_info), detail::boot_info.ram_disk_sectors};

	vga_print("QKernel at 0x"sv);	// where it was loaded (it runs at paging::KERNEL_BASE + that)
	vga_printhex(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(__text_start) - qos::paging::KERNEL_BASE), 8);
	vga_print(", boot drive 0x"sv);
	vga_printhex(detail::boot_info.boot_drive, 2);
	vga_putchar('\n');
	detail::print_cpu();
	vga_print("GDT + TSS 0x"sv);
	vga_printhex(qos::gdt::TSS, 2);
	vga_print("; paging on, read-only 0x"sv);
	vga_printhex(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(__text_start) - qos::paging::KERNEL_BASE), 8);
	vga_print("..0x"sv);
	vga_printhex(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(__rodata_end) - qos::paging::KERNEL_BASE), 8);
	vga_putchar('\n');
	detail::print_memory(detail::boot_info);
	qos::clock::init();	// before the APs start: they only read it
	qos::apic::init();
	qos::apic::print_status();
	if (qos::apic::enable()) {	// Docs/APIC.md, milestone 3
		vga_println(qos::apic::self_test() ? "APIC: enabled, self-test ok"sv : "APIC: enabled, self-test FAILED"sv);
		// Docs/APIC.md, milestone 4: interrupts on in the kernel from here;
		// the handler only counts
		if (qos::apic::start_timer(detail::TIMER_HZ)) {
			asm volatile("sti");
			vga_print("timer: 100 Hz, LAPIC count 0x"sv);
			vga_printhex(qos::apic::timer_count_per_tick(), 8);
			vga_println(" per tick"sv);
		} else {
			vga_println("timer: not started (no PIT?)"sv);
		}
		const auto keyboard_vector = qos::keyboard::init();	// milestone 5: publishes on keyboard::TOPIC
		if (keyboard_vector != 0) {
			vga_print("keyboard: IRQ 1 on vector 0x"sv);
			vga_printhex(keyboard_vector, 2);
			vga_putchar('\n');
		} else {
			vga_println("keyboard: IRQ 1 not routed"sv);
		}
		qos::smp::start_application_processors();	// Docs/SMP.md, milestone 1
		qos::smp::print_status();
	}
	detail::print_randomness(qos::randomness::init());	// Docs/Random.md: the HPET started, about 18 ms

	if (!qos::events::register_exports()) {
		vga_println("events: exports not registered"sv);
	}
	if (!qos::debug::register_exports()) {
		vga_println("debug: exports not registered"sv);
	}
	if (!qos::programs::register_exports()) {
		vga_println("programs: exports not registered"sv);
	}
	if (!qos::modules::register_exports()) {
		vga_println("modules: exports not registered"sv);
	}
	if (!qos::acpi::register_exports()) {
		vga_println("acpi: exports not registered"sv);
	}
	if (!qos::heap::register_exports()) {
		vga_println("memory: exports not registered"sv);
	}
	if (!qos::clock::register_exports()) {
		vga_println("uptime: exports not registered"sv);
	}
	if (!qos::cpu::register_exports()) {
		vga_println("cpus: exports not registered"sv);
	}
	if (!qos::randomness::register_exports()) {
		vga_println("randomness: exports not registered"sv);
	}
	if (!qos::keyboard::register_exports()) {
		vga_println("keyboard: exports not registered"sv);
	}
	if (!qos::threads::register_exports()) {
		vga_println("threads: exports not registered"sv);
	}
	if (!qos::device_interrupts::register_exports()) {
		vga_println("interrupts: exports not registered"sv);
	}
	qos::signatures::init(detail::boot_info);	// the keys the modules' signatures are checked with
	detail::install_modules(detail::boot_info, detail::module_environment);
	qos::screen::attach_terminals();	// the module channels' terminals take the screen
	detail::print_disks();
	detail::run_startup();
	detail::print_clock();
	qos::forwarded_calls::serve_forever();	// the programs' system calls, from now on
}

} // namespace qos::kernel
