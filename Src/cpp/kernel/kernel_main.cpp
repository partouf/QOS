// QKernel main, called by qkernel.asm with the BootInfo from stage 2
#include "qos/qos.h"
#include "qos/boot_info.h"
#include "qos/idt.h"
#include "qos/kernel_layout.h"
#include "qos/paging.h"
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

	qos::paging::init();
	vga_print("Paging on: CR0=0x"sv);
	vga_printhex(qos::paging::read_cr0(), 8);
	vga_print(" CR3=0x"sv);
	vga_printhex(qos::paging::read_cr3(), 8);
	vga_println(", first 4MB mapped 1:1"sv);
	vga_print("Read-only: 0x"sv);
	vga_printhex(reinterpret_cast<std::uintptr_t>(__text_start), 8);
	vga_print("..0x"sv);
	vga_printhex(reinterpret_cast<std::uintptr_t>(__rodata_end), 8);
	vga_println(" (.text, .rodata)"sv);
}
