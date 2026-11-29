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

std::string_view memory_type_name(const std::uint32_t type)
{
	switch (type) {
	case qos::MemoryRange::USABLE: return "usable"sv;
	case qos::MemoryRange::RESERVED: return "reserved"sv;
	case qos::MemoryRange::ACPI_RECLAIMABLE: return "ACPI reclaimable"sv;
	case qos::MemoryRange::ACPI_NVS: return "ACPI NVS"sv;
	case qos::MemoryRange::BAD: return "bad"sv;
	default: return "unknown"sv;
	}
}

void print_hex64(const std::uint64_t value)
{
	vga_printhex(static_cast<std::uint32_t>(value >> 32), 8);
	vga_printhex(static_cast<std::uint32_t>(value), 8);
}

void print_memory_map()
{
	vga_println("Physical memory (BIOS E820):"sv);
	std::uint64_t usable = 0;
	for (std::uint32_t i = 0; i < boot_info.memory_map_count; ++i) {
		const auto &range = boot_info.memory_map[i];
		vga_print("  "sv);
		print_hex64(range.base);
		vga_print(" - "sv);
		print_hex64(range.base + range.length - 1);
		vga_putchar(' ');
		vga_println(memory_type_name(range.type));
		if (range.type == qos::MemoryRange::USABLE) {
			usable += range.length;
		}
	}
	vga_print("  usable: 0x"sv);
	print_hex64(usable);
	vga_print(" bytes ("sv);
	vga_printhex(static_cast<std::uint32_t>(usable >> 20), 4);
	vga_println(" hex MB)"sv);
}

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

	print_memory_map();
}
