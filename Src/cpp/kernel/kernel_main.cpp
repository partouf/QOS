// QKernel main, called by qkernel.asm with the BootInfo from stage 2
#include "qos/qos.h"
#include "qos/boot_info.h"
#include "qos/frames.h"
#include "qos/idt.h"
#include "qos/kernel_layout.h"
#include "qos/paging.h"
#include "qos/stacks.h"
#include "qos/vga.h"

#include <cstdint>
#include <string_view>

using namespace std::literals;

// Internal to this file
namespace qos::kernel::detail {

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

// Where virtual address maps to, or "not mapped"
void print_translation(const std::uintptr_t address)
{
	vga_print("    0x"sv);
	vga_printhex(address, 8);
	std::uintptr_t physical = 0;
	if (qos::paging::translate(address, physical)) {
		vga_print(" -> physical 0x"sv);
		vga_printhex(physical, 8);
		vga_putchar('\n');
	} else {
		vga_println(" -> not mapped"sv);
	}
}

// Map a fresh frame at 0x400000 (above the first 4MB, so it needs a new
// page table), map the same frame a second time at 0x80000000, then unmap
// the first one again.
void mapping_test()
{
	constexpr std::uintptr_t FIRST = 0x00400000;
	constexpr std::uintptr_t SECOND = 0x80000000;

	vga_println("Mapping test:"sv);
	const auto free_before = qos::frames::free_count();
	const auto frame = qos::frames::allocate();
	if (frame == 0 || !qos::paging::map(FIRST, frame, qos::paging::WRITABLE)
		|| !qos::paging::map(SECOND, frame, qos::paging::WRITABLE)) {
		vga_println("  map FAILED"sv);
		return;
	}
	vga_print("  frame 0x"sv);
	vga_printhex(frame, 8);
	vga_print(" mapped twice, frames used: "sv);
	vga_printhex(free_before - qos::frames::free_count(), 2);
	vga_println(" (frame + 2 new page tables)"sv);
	print_translation(FIRST);
	print_translation(SECOND);

	auto *first = reinterpret_cast<volatile std::uint32_t *>(FIRST);
	auto *second = reinterpret_cast<volatile std::uint32_t *>(SECOND);
	*first = 0xC0FFEE42;
	vga_print("  write 0xC0FFEE42 at 0x00400000, read at 0x80000000: 0x"sv);
	vga_printhex(*second, 8);
	vga_putchar('\n');

	qos::paging::unmap(FIRST);
	vga_println("  after unmap(0x00400000):"sv);
	print_translation(FIRST);
	print_translation(SECOND);
}

std::uint32_t read_esp()
{
	std::uint32_t esp;
	asm volatile("mov %0, esp" : "=r"(esp));
	return esp;
}

// Runs on the new stack (via call_on_stack)
void on_new_stack()
{
	vga_print("  running on the new stack, ESP = 0x"sv);
	vga_printhex(read_esp(), 8);
	vga_putchar('\n');
}

void stack_test()
{
	vga_println("Stack test:"sv);
	const auto free_before = qos::frames::free_count();

	qos::stacks::Stack stack;
	if (!qos::stacks::allocate(4, stack)) {
		vga_println("  allocate FAILED"sv);
		return;
	}
	vga_print("  4 pages: bottom 0x"sv);
	vga_printhex(stack.bottom, 8);
	vga_print(" top 0x"sv);
	vga_printhex(stack.top, 8);
	vga_print(", frames used: "sv);
	vga_printhex(free_before - qos::frames::free_count(), 2);
	vga_putchar('\n');
	print_translation(stack.bottom - qos::paging::PAGE_SIZE);	// guard page
	print_translation(stack.bottom);
	print_translation(stack.top - 4);

	vga_print("  kernel_main ESP = 0x"sv);
	vga_printhex(read_esp(), 8);
	vga_putchar('\n');
	qos::stacks::call_on_stack(stack.top, on_new_stack);
	vga_print("  back, ESP = 0x"sv);
	vga_printhex(read_esp(), 8);
	vga_putchar('\n');

	qos::stacks::free(stack);
	vga_print("  after free: frames used: "sv);
	vga_printhex(free_before - qos::frames::free_count(), 2);
	vga_putchar('\n');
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

} // namespace qos::kernel::detail

using namespace qos::kernel::detail;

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

	qos::frames::init(boot_info);
	vga_print("Frames: 0x"sv);
	vga_printhex(qos::frames::free_count(), 8);
	vga_print(" free of 0x"sv);
	vga_printhex(qos::frames::total_count(), 8);
	vga_println(" (4KB each)"sv);

	const auto a = qos::frames::allocate();
	const auto b = qos::frames::allocate();
	const auto c = qos::frames::allocate();
	vga_print("  allocate x3: 0x"sv);
	vga_printhex(a, 8);
	vga_print(" 0x"sv);
	vga_printhex(b, 8);
	vga_print(" 0x"sv);
	vga_printhex(c, 8);
	vga_putchar('\n');
	qos::frames::free(b);
	const auto d = qos::frames::allocate();
	vga_print("  free the second, allocate: 0x"sv);
	vga_printhex(d, 8);
	vga_println(d == b ? " (same frame)"sv : " (DIFFERENT)"sv);
	vga_print("  free now: 0x"sv);
	vga_printhex(qos::frames::free_count(), 8);
	vga_putchar('\n');

	mapping_test();
	stack_test();
}
