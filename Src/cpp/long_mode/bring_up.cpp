// kernel_main of the 64-bit image while QKernel is brought up in long mode
// step by step (Docs/LongMode.md, Steps): what is 64-bit already runs here,
// in kernel_main.cpp's order. It goes once kernel_main.cpp itself builds
// for the 64-bit image. Only that build compiles this folder.
#include "qos/abi/boot_info.h"
#include "qos/idt.h"
#include "qos/kernel/gdt.h"
#include "qos/uart.h"
#include "qos/vga.h"

#include <string_view>

namespace qos::long_mode::detail {

constinit qos::BootInfo boot_info;	// stage 2's copy lives in memory QKernel may reuse
constinit qos::gdt::Table gdt;		// the boot processor's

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

	qos::gdt::prepare(qos::long_mode::detail::gdt, 0);
	qos::gdt::load(qos::long_mode::detail::gdt);
	qos::idt::init();
	vga_print("GDT + TSS 0x"sv);
	vga_printhex(qos::gdt::TSS, 2);
	vga_println(" (64-bit), IDT with 64-bit gates"sv);

	vga_println("QKernel: that is the 64-bit kernel so far: halted"sv);
}
