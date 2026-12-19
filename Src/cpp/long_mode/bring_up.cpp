// kernel_main of the 64-bit image while QKernel is brought up in long mode
// step by step (Docs/LongMode.md, Steps): what is 64-bit already runs here,
// in kernel_main.cpp's order. It goes once kernel_main.cpp itself builds
// for the 64-bit image. Only that build compiles this folder.
#include "qos/abi/boot_info.h"
#include "qos/cpuid.h"
#include "qos/idt.h"
#include "qos/kernel/apic.h"
#include "qos/kernel/clock.h"
#include "qos/kernel/cpu.h"
#include "qos/kernel/device_memory.h"
#include "qos/kernel/divide.h"
#include "qos/kernel/fpu.h"
#include "qos/kernel/frames.h"
#include "qos/kernel/gdt.h"
#include "qos/kernel/irq.h"
#include "qos/kernel/keyboard.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/pic.h"
#include "qos/kernel/serial_port.h"
#include "qos/kernel/smp.h"
#include "qos/uart.h"
#include "qos/vga.h"

#include <string_view>

namespace qos::long_mode::detail {

constinit qos::BootInfo boot_info;	// stage 2's copy lives in memory QKernel may reuse
constexpr std::uint32_t TIMER_HZ = 100;
constexpr std::uint32_t TICKS_TO_WAIT = 30;	// before the timer line: 0.3 s

// As kernel_main.cpp's
void print_memory()
{
	using namespace std::literals;
	std::uint64_t usable = 0;
	std::uint32_t ranges = 0;
	for (std::uint32_t i = 0; i < boot_info.memory_map_count; ++i) {
		if (boot_info.memory_map[i].type == qos::MemoryRange::USABLE) {
			usable += boot_info.memory_map[i].length;
			++ranges;
		}
	}
	vga_print("Memory: 0x"sv);
	vga_printhex(static_cast<std::uint32_t>(usable >> 20), 4);
	vga_print(" MB usable in "sv);
	vga_printhex(ranges, 2);
	vga_print(" ranges, 0x"sv);
	vga_printhex(qos::frames::free_count(), 8);
	vga_println(" frames free"sv);
}

// As kernel_main.cpp's
void print_cpu()
{
	using namespace std::literals;
	const auto cpu = qos::cpuid::detect();
	vga_print("CPU: PAE "sv);
	vga_print(cpu.has_edx(qos::cpuid::EDX_PAE) ? "yes"sv : "no"sv);
	vga_print(", NX "sv);
	vga_print(cpu.has_ext_edx(qos::cpuid::EXT_EDX_NX) ? "yes"sv : "no"sv);
	vga_print("; paging 4 levels "sv);
	vga_println(qos::paging::no_execute() ? "with NX"sv : "without NX"sv);
}

// As kernel_main.cpp's print_clock
void print_clock()
{
	using namespace std::literals;
	vga_print("timer: 0x"sv);
	vga_printhex(qos::apic::ticks(), 8);
	vga_print(" ticks, clock 0x"sv);
	vga_printhex(static_cast<std::uint32_t>(qos::divide::u64_by_u32(qos::clock::monotonic(), 1000000)), 8);
	vga_print(" ms, "sv);
	qos::clock::print_utc(qos::clock::utc());
	vga_putchar('\n');
}

} // namespace qos::long_mode::detail

QOS_C_CALL void kernel_main(const qos::BootInfo *const info)
{
	using namespace std::literals;
	if (info == nullptr || info->magic != qos::BootInfo::MAGIC) {
		return;		// nothing sensible to do without it
	}
	auto &boot_info = qos::long_mode::detail::boot_info;
	boot_info = *info;

	// continue the screen where stage 2 stopped
	vga_cursor = boot_info.vga_cursor;
	vga_attr = boot_info.vga_attr;
	qos::uart::init();	// the screen output also goes to COM1 again
	vga_println("QKernel: in long mode, 64-bit code (the 64-bit image, being built: Docs/LongMode.md)"sv);

	qos::serial_port::init();	// through a buffer, under the port's own lock

	qos::gdt::prepare(qos::cpu::get(0).gdt, 0);
	qos::gdt::load(qos::cpu::get(0).gdt);
	qos::idt::init();
	qos::fpu::init();
	qos::pic::init();	// IRQs to 0x20-0x2F, all masked
	qos::irq::init();
	qos::paging::init();
	qos::paging::init_attributes();
	qos::frames::init(boot_info);
	qos::device_memory::init(boot_info);
	qos::frames::init_high(boot_info);
	vga_print("GDT + TSS 0x"sv);
	vga_printhex(qos::gdt::TSS, 2);
	vga_println(" (64-bit), IDT with 64-bit gates; paging in 4 levels, the PML4's last entry recursive"sv);
	qos::long_mode::detail::print_cpu();
	qos::long_mode::detail::print_memory();
	qos::clock::init();
	qos::apic::init();
	qos::apic::print_status();
	if (qos::apic::enable()) {
		vga_println(qos::apic::self_test() ? "APIC: enabled, self-test ok"sv : "APIC: enabled, self-test FAILED"sv);
		if (qos::apic::start_timer(qos::long_mode::detail::TIMER_HZ)) {
			asm volatile("sti");
			vga_print("timer: 100 Hz, LAPIC count 0x"sv);
			vga_printhex(qos::apic::timer_count_per_tick(), 8);
			vga_println(" per tick"sv);
		} else {
			vga_println("timer: not started (no PIT?)"sv);
		}
		const auto keyboard_vector = qos::keyboard::init();
		if (keyboard_vector != 0) {
			vga_print("keyboard: IRQ 1 on vector 0x"sv);
			vga_printhex(keyboard_vector, 2);
			vga_putchar('\n');
		} else {
			vga_println("keyboard: IRQ 1 not routed"sv);
		}
		qos::smp::start_application_processors();
		qos::smp::print_status();
		while (qos::apic::ticks() < qos::long_mode::detail::TICKS_TO_WAIT) {
			asm volatile("hlt");	// the timer wakes it
		}
		qos::long_mode::detail::print_clock();
	}

	vga_println("QKernel: that is the 64-bit kernel so far: halted"sv);
}
