// QKernel main, called by qkernel.asm with the BootInfo from stage 2
#include "qos/qos.h"
#include "qos/boot_info.h"
#include "qos/idt.h"
#include "qos/vga.h"

#include <cstdint>
#include <string_view>

using namespace std::literals;

namespace {

qos::BootInfo boot_info;	// own copy: stage 2's memory may be reused

} // namespace

QOS_C_CALL void kernel_main(const qos::BootInfo *info)
{
	if (info == nullptr || info->magic != qos::BootInfo::MAGIC) {
		return;		// nothing sensible to do without it
	}
	boot_info = *info;

	// continue the screen where stage 2 stopped
	vga_cursor = boot_info.vga_cursor;
	vga_attr = boot_info.vga_attr;
	qos::idt::init();

	vga_print("QKernel running at 0x"sv);
	vga_printhex(reinterpret_cast<std::uintptr_t>(&kernel_main), 8);
	vga_print(", boot drive 0x"sv);
	vga_printhex(boot_info.boot_drive, 2);
	vga_putchar('\n');
}
