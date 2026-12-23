// Restarting the machine (see qos::acpi::restart in qos/kernel/acpi.h)
#include "qos/kernel/acpi.h"
#include "qos/kernel/device_memory.h"
#include "qos/kernel/serial_port.h"
#include "qos/interrupts.h"
#include "qos/io.h"
#include "qos/vga.h"

#include <cstdint>

namespace qos::acpi::detail {

// The FADT's reset fields (ACPI 2.0 and later: a table of at least 129 bytes)
constexpr std::uint32_t FADT_FLAGS = 112;
constexpr std::uint32_t FADT_RESET_VALUE = 128;
constexpr std::uint32_t FADT_RESET_FIELDS_END = FADT_RESET_VALUE + 1;
constexpr std::uint32_t RESET_REG_SUP = 1u << 10;	// FADT flag: RESET_REG and RESET_VALUE are valid

// The Generic Address Structure of RESET_REG (FADT offset 116)
struct [[gnu::packed]] GenericAddress {
	std::uint8_t address_space;
	std::uint8_t bit_width;
	std::uint8_t bit_offset;
	std::uint8_t access_size;
	std::uint64_t address;
};
static_assert(sizeof(GenericAddress) == 12);

struct [[gnu::packed]] FadtResetFields {
	std::uint32_t flags;
	GenericAddress reset_register;
	std::uint8_t reset_value;
};
static_assert(sizeof(FadtResetFields) == FADT_RESET_FIELDS_END - FADT_FLAGS);

constexpr std::uint8_t SPACE_MEMORY = 0;
constexpr std::uint8_t SPACE_IO = 1;

// The chipset's reset control register (Intel and AMD southbridges)
constexpr std::uint16_t RESET_CONTROL = 0xCF9;
constexpr std::uint8_t RESET_HARD = 0x02;		// bit 1: a full reset, not only the processor
constexpr std::uint8_t RESET_HARD_NOW = 0x06;		// and bit 2: carry it out

// The keyboard controller: its command 0xFE pulses the processor's reset line
constexpr std::uint16_t KEYBOARD_STATUS = 0x64;
constexpr std::uint8_t KEYBOARD_INPUT_FULL = 1u << 1;
constexpr std::uint8_t KEYBOARD_PULSE_RESET = 0xFE;
constexpr std::uint32_t KEYBOARD_TRIES = 100000;

// The POST code port: reading it does nothing and takes about a microsecond
constexpr std::uint16_t UNUSED_PORT = 0x80;
constexpr std::uint32_t SETTLE_READS = 200000;
// The UART's FIFO, 16 characters, takes about 1.4 ms at 115200 baud
constexpr std::uint32_t DRAIN_READS = 5000;

void wait_reads(const std::uint32_t count)
{
	for (std::uint32_t i = 0; i < count; ++i) {
		static_cast<void>(inb(UNUSED_PORT));
	}
}

// The way tried, on the screen and on COM1 at once (the boot processor's
// loop, which would send it later, doesn't run again)
void announce(const char *way)
{
	vga_println(way);
	serial_port::send_buffered_before_halt();
	wait_reads(DRAIN_READS);	// the last characters out before the reset
}

// Give a reset that was asked for the time to happen before trying the next way
void let_reset_happen()
{
	wait_reads(SETTLE_READS);
}

// Through the FADT's reset register, if it has one QOS can write
void reset_through_fadt()
{
	const auto fadt = find("FACP");
	if (fadt == ::acpi::NONE) {
		return;
	}
	FadtResetFields fields;
	if (read(fadt, FADT_FLAGS, &fields, sizeof(fields)) != sizeof(fields) || (fields.flags & RESET_REG_SUP) == 0) {
		return;
	}
	const auto &reset = fields.reset_register;
	if (reset.address_space == SPACE_IO && reset.address <= 0xFFFF) {
		announce("Restarting: the ACPI reset register (I/O)");
		outb(static_cast<std::uint16_t>(reset.address), fields.reset_value);
		let_reset_happen();
	} else if (reset.address_space == SPACE_MEMORY) {
		const auto mapped = device_memory::map(reset.address, 1);
		if (mapped != 0) {
			announce("Restarting: the ACPI reset register (memory)");
			*reinterpret_cast<volatile std::uint8_t *>(mapped) = fields.reset_value;
			let_reset_happen();
		}
	}
	// PCI configuration space (2): left to the reset control register below
}

void reset_through_reset_control()
{
	announce("Restarting: the reset control register");
	outb(RESET_CONTROL, RESET_HARD);
	outb(RESET_CONTROL, RESET_HARD_NOW);
	let_reset_happen();
}

void reset_through_keyboard_controller()
{
	announce("Restarting: the keyboard controller");
	for (std::uint32_t i = 0; i < KEYBOARD_TRIES && (inb(KEYBOARD_STATUS) & KEYBOARD_INPUT_FULL) != 0; ++i) {
	}
	outb(KEYBOARD_STATUS, KEYBOARD_PULSE_RESET);
	let_reset_happen();
}

// An interrupt with an empty interrupt table: #GP, a double fault, then a
// triple fault, which the chipset turns into a reset (a shutdown on the few
// that don't, which halts the machine)
[[noreturn]] void triple_fault()
{
	announce("Restarting: a triple fault");
	const struct [[gnu::packed]] {
		std::uint16_t limit;
		std::uintptr_t base;	// LIDT reads 6 bytes in 32-bit code, 10 in 64-bit code
	} empty_table{0, 0};
	for (;;) {
		asm volatile("lidt %0; int3" : : "m"(empty_table));
	}
}

} // namespace qos::acpi::detail

namespace qos::acpi {

[[noreturn]] QOS_CALL void restart()
{
	const interrupts::Off off;
	detail::reset_through_fadt();
	detail::reset_through_reset_control();
	detail::reset_through_keyboard_controller();
	detail::triple_fault();
}

} // namespace qos::acpi
