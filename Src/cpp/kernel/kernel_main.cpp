// QKernel main, called by qkernel.asm with the BootInfo from stage 2
#include "qos/qos.h"
#include "qos/boot_info.h"
#include "qos/cpuid.h"
#include "qos/frames.h"
#include "qos/gdt.h"
#include "qos/idt.h"
#include "qos/kernel_layout.h"
#include "qos/paging.h"
#include "qos/memory.h"
#include "qos/syscall.h"
#include "qos/usermode.h"
#include "qos/vga.h"

#include <cstdint>
#include <string_view>

using namespace std::literals;

// Internal to this file
namespace qos::kernel::detail {

qos::BootInfo boot_info;	// own copy: stage 2's memory may be reused

void print_yesno(const bool value)
{
	vga_print(value ? "yes"sv : "no"sv);
}

void print_cpu()
{
	const auto cpu = qos::cpuid::detect();
	vga_print("CPU: PAE "sv);
	print_yesno(cpu.has(qos::cpuid::EDX_PAE));
	vga_print(", NX "sv);
	print_yesno(cpu.has_ext(qos::cpuid::EXT_EDX_NX));
	vga_putchar('\n');
}

void print_memory()
{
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

// TEMPORARY (part 3c): copy the test program from user_test.inc to a user
// page and run it in ring 3 with a user stack page of its own
extern "C" char USER_TEST_START[], USER_TEST_END[];
constexpr std::uintptr_t USER_TEST_ADDRESS = 0x00400000;	// must match user_test.inc
constexpr std::uintptr_t USER_STACK_TOP = 0x00800000;

void run_user_test()
{
	using namespace qos::paging;
	const auto code_frame = qos::frames::allocate();
	const auto stack_frame = qos::frames::allocate();
	if (code_frame == 0 || stack_frame == 0
		|| !map(USER_TEST_ADDRESS, code_frame, USER | WRITABLE)
		|| !map(USER_STACK_TOP - PAGE_SIZE, stack_frame, USER | WRITABLE)) {
		vga_println("user test: map FAILED"sv);
		return;
	}
	memcpy(reinterpret_cast<void *>(USER_TEST_ADDRESS), USER_TEST_START, USER_TEST_END - USER_TEST_START);
	map(USER_TEST_ADDRESS, code_frame, USER);	// now read-only for everyone

	vga_println("Running the test program in ring 3:"sv);
	const auto code = qos::usermode::run(USER_TEST_ADDRESS, USER_STACK_TOP);
	vga_print("Back in the kernel, exit code 0x"sv);
	vga_printhex(code, 8);
	vga_putchar('\n');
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
	qos::gdt::init();
	qos::idt::init();
	qos::syscall::init();
	qos::paging::init();
	qos::frames::init(boot_info);

	vga_print("QKernel at 0x"sv);
	vga_printhex(reinterpret_cast<std::uintptr_t>(__text_start), 8);
	vga_print(", boot drive 0x"sv);
	vga_printhex(boot_info.boot_drive, 2);
	vga_putchar('\n');
	print_cpu();
	vga_print("GDT + TSS 0x"sv);
	vga_printhex(qos::gdt::TSS, 2);
	vga_print("; paging on, read-only 0x"sv);
	vga_printhex(reinterpret_cast<std::uintptr_t>(__text_start), 8);
	vga_print("..0x"sv);
	vga_printhex(reinterpret_cast<std::uintptr_t>(__rodata_end), 8);
	vga_putchar('\n');
	print_memory();

	// TEMPORARY: run the test program from user_test.inc in ring 3
	run_user_test();
}
