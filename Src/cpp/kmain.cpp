// Stage 2 main, called by corestg2.asm once segments, stack and sections are set up
#include "qos/qos.h"
#include "qos/cpuid.h"
#include "qos/idt.h"
#include "qos/square.h"
#include "qos/vga.h"

#include <string_view>

using namespace std::literals;

namespace {

void print_yesno(const bool value)
{
	vga_print(value ? "yes"sv : "no"sv);
}

} // namespace

QOS_C_CALL void kmain()
{
	vga_init();
	qos::idt::init();
	const auto cpu = qos::cpuid::detect();

	vga_println("Test, test"sv);

	vga_print("PAE: "sv);
	print_yesno(cpu.has(qos::cpuid::EDX_PAE));
	vga_print("  NX: "sv);
	print_yesno(cpu.has_ext(qos::cpuid::EXT_EDX_NX));
	vga_putchar('\n');

	vga_print("square(7) = 0x"sv);
	vga_printhex(square(7), 8);
	vga_putchar('\n');

	int local = 0;
	square_ptr(9, &local);
	vga_print("square_ptr(9, &local) = 0x"sv);
	vga_printhex(local, 8);
	vga_putchar('\n');
}
