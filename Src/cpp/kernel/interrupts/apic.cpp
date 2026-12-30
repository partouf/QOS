// The local APIC and the I/O APIC (see qos/kernel/apic.h)
#include "qos/kernel/apic.h"
#include "qos/kernel/cpu.h"
#include "qos/kernel/pit.h"
#include "qos/kernel/tick_functions.h"
#include "qos/kernel/acpi.h"
#include "qos/cpuid.h"
#include "qos/memory.h"
#include "qos/kernel/paging.h"
#include "qos/vga.h"

#include <cstdint>
#include <string_view>

namespace qos::apic::detail {

constexpr std::uint32_t MMIO = paging::WRITABLE | paging::CACHE_DISABLE | paging::WRITE_THROUGH | paging::NO_EXECUTE;

// No member initialisers: zero, in .bss (status NOT_PROBED)
Info found_apic;
acpi::Madt found_madt;	// the MADT as init() read it
bool mapped;	// both register pages are mapped (only then are they read)

constexpr std::uint32_t SVR_ENABLE = 1u << 8;
constexpr std::uint32_t ICR_DELIVERY_FIXED = 0;	// delivery mode: a normal interrupt on the vector (not NMI, INIT, ...)
constexpr std::uint32_t ICR_DELIVERY_INIT = 5u << 8;
constexpr std::uint32_t ICR_DELIVERY_STARTUP = 6u << 8;
constexpr std::uint32_t ICR_LEVEL_ASSERT = 1u << 14;
constexpr std::uint32_t ICR_DESTINATION_SHIFT = 24;	// in ICR_HIGH: the APIC ID
constexpr std::uint32_t ICR_SELF = 1u << 18;		// destination shorthand: this processor
constexpr std::uint32_t ICR_PENDING = 1u << 12;		// delivery status: not sent yet
constexpr std::uint32_t WAIT_LIMIT = 1000000;		// polls before giving up

constexpr std::uint32_t LVT_MASKED = 1u << 16;
constexpr std::uint32_t REDIRECTION_ACTIVE_LOW = 1u << 13;
constexpr std::uint32_t REDIRECTION_LEVEL = 1u << 15;
constexpr std::uint32_t IO_APIC_LAST_VECTOR = 0x57;	// the last stub in irq.inc
constexpr std::uint32_t LVT_TIMER_PERIODIC = 1u << 17;
constexpr std::uint32_t TIMER_DIVIDE_BY_16 = 0x3;
constexpr std::uint32_t CALIBRATION_HZ = 100;			// measured over 1/100 s
constexpr std::uint32_t CALIBRATION_PIT_COUNT = pit::FREQUENCY / CALIBRATION_HZ;
constexpr std::uint32_t PIT_WAIT_LIMIT = 100000000;		// polls of port 0x61, far over 10 ms

std::uint32_t count_per_tick;
std::uint32_t count_per_millisecond;	// the same rate on every processor (the bus clock)

// Counted by the handlers (volatile: an interrupt changes them)
volatile std::uint32_t spurious_interrupts;
volatile std::uint32_t errors;
volatile std::uint32_t error_status;
volatile std::uint32_t self_tests;
volatile std::uint32_t timer_ticks;

} // namespace qos::apic::detail

using namespace qos::apic::detail;

namespace qos::apic {

QOS_CALL Status init()
{
	const auto cpu = cpuid::detect();
	found_apic.x2apic = cpu.has_ecx(cpuid::ECX_X2APIC);
	found_apic.tsc_deadline = cpu.has_ecx(cpuid::ECX_TSC_DEADLINE);
	if (!cpu.has_edx(cpuid::EDX_APIC) || !cpu.has_edx(cpuid::EDX_MSR)) {
		return found_apic.status = Status::NO_APIC;
	}
	const auto base = cpuid::read_msr(cpuid::MSR_APIC_BASE);
	found_apic.bsp = (base & cpuid::APIC_BASE_BSP) != 0;
	found_apic.lapic_address = static_cast<std::uint32_t>(base) & cpuid::APIC_BASE_ADDRESS;
	if ((base & cpuid::APIC_BASE_ENABLE) == 0) {
		return found_apic.status = Status::SWITCHED_OFF;
	}
	if ((base & cpuid::APIC_BASE_X2APIC) != 0) {
		return found_apic.status = Status::X2APIC_MODE;
	}
	if (!acpi::read_madt(found_madt)) {
		return found_apic.status = Status::NO_MADT;
	}
	if (found_madt.io_apic_count == 0) {
		return found_apic.status = Status::NO_IO_APIC;
	}

	paging::map(paging::LAPIC_PAGE, frames::frame_at(found_apic.lapic_address), MMIO);
	const auto &io = found_madt.io_apics[0];
	found_apic.io_apic_address = io.address;
	found_apic.gsi_base = io.gsi_base;
	paging::map(paging::IO_APIC_PAGE, frames::frame_at(io.address), MMIO);
	mapped = true;

	const auto version = lapic_read(LAPIC_VERSION);
	found_apic.lapic_id = static_cast<std::uint8_t>(lapic_read(LAPIC_ID) >> 24);
	found_apic.lapic_version = static_cast<std::uint8_t>(version);
	found_apic.lvt_count = static_cast<std::uint8_t>(((version >> 16) & 0xFF) + 1);

	const auto io_version = io_apic_read(IO_APIC_VERSION);
	found_apic.io_apic_id = static_cast<std::uint8_t>((io_apic_read(IO_APIC_ID) >> 24) & 0x0F);
	found_apic.io_apic_version = static_cast<std::uint8_t>(io_version);
	found_apic.io_apic_inputs = ((io_version >> 16) & 0xFF) + 1;
	return found_apic.status = Status::READY;
}

QOS_CALL const Info &info()
{
	return found_apic;
}

QOS_CALL const acpi::Madt &madt()
{
	return found_madt;
}

QOS_CALL std::uint32_t lapic_read(const std::uint32_t reg)
{
	if (!mapped) {
		return 0;
	}
	return peek<std::uint32_t>(paging::LAPIC_PAGE + reg);
}

QOS_CALL void lapic_write(const std::uint32_t reg, const std::uint32_t value)
{
	if (mapped) {
		poke<std::uint32_t>(paging::LAPIC_PAGE + reg, value);
	}
}

QOS_CALL bool enable()
{
	if (!mapped) {
		return false;
	}
	// enabled first: while the APIC is software-disabled (as after INIT on an
	// AP) every LVT entry stays masked, whatever is written to it
	lapic_write(LAPIC_SVR, SVR_ENABLE | SPURIOUS_VECTOR);
	lapic_write(LAPIC_TPR, 0);
	lapic_write(LAPIC_LVT_ERROR, ERROR_VECTOR);	// unmasked
	lapic_write(LAPIC_LVT_LINT0, LVT_MASKED);
	take_error_status();	// clear what may be there from before
	return true;
}

QOS_CALL bool start_timer(const std::uint32_t hz)
{
	if (!mapped || hz == 0) {
		return false;
	}
	lapic_write(LAPIC_LVT_TIMER, LVT_MASKED | TIMER_VECTOR);	// one-shot, no interrupt
	lapic_write(LAPIC_TIMER_DIVIDE, TIMER_DIVIDE_BY_16);
	pit::start_countdown(CALIBRATION_PIT_COUNT);
	lapic_write(LAPIC_TIMER_INITIAL, 0xFFFFFFFF);
	std::uint32_t polls = 0;
	while (!pit::countdown_done() && ++polls < PIT_WAIT_LIMIT) {
	}
	const std::uint32_t counted = 0xFFFFFFFF - lapic_read(LAPIC_TIMER_CURRENT);
	lapic_write(LAPIC_TIMER_INITIAL, 0);	// stop
	// 32-bit only: QKernel has no 64-bit division (no libgcc)
	if (polls == PIT_WAIT_LIMIT || counted == 0 || counted > 0xFFFFFFFF / CALIBRATION_HZ) {
		return false;
	}
	count_per_tick = counted * CALIBRATION_HZ / hz;
	count_per_millisecond = counted * CALIBRATION_HZ / 1000;
	lapic_write(LAPIC_LVT_TIMER, LVT_TIMER_PERIODIC | TIMER_VECTOR);
	lapic_write(LAPIC_TIMER_INITIAL, count_per_tick);	// starts it
	return true;
}

QOS_CALL std::uint32_t ticks()
{
	return timer_ticks;
}

QOS_CALL std::uint32_t timer_count_per_tick()
{
	return count_per_tick;
}

QOS_CALL void interrupt_after(const std::uint8_t vector, const std::uint32_t microseconds)
{
	constexpr std::uint32_t MICROSECONDS_PER_MILLISECOND = 1000;
	if (!mapped || (lapic_read(LAPIC_LVT_TIMER) & LVT_TIMER_PERIODIC) != 0) {
		return;
	}
	const auto count = count_per_millisecond * (microseconds / MICROSECONDS_PER_MILLISECOND)
		+ count_per_millisecond * (microseconds % MICROSECONDS_PER_MILLISECOND) / MICROSECONDS_PER_MILLISECOND;
	lapic_write(LAPIC_TIMER_DIVIDE, TIMER_DIVIDE_BY_16);
	lapic_write(LAPIC_LVT_TIMER, vector);	// one-shot, unmasked
	lapic_write(LAPIC_TIMER_INITIAL, count + 1);	// 0 would stop it
}

QOS_CALL void nap(const std::uint32_t microseconds)
{
	constexpr std::uint32_t EFLAGS_IF = 1u << 9;
	constexpr std::uint32_t MICROSECONDS_MAX = 100000;	// 0.1 s: no overflow below
	const auto count = count_per_millisecond * (microseconds < MICROSECONDS_MAX ? microseconds : MICROSECONDS_MAX) / 1000;
	if (!mapped || count == 0 || (lapic_read(LAPIC_LVT_TIMER) & LVT_TIMER_PERIODIC) != 0) {
		asm volatile("pause");
		return;
	}
	std::uintptr_t flags;
	asm volatile("pushf; pop %0" : "=r"(flags));
	asm volatile("cli" : : : "memory");
	cpu::here().is_alarm_running = false;	// its timer is this one
	lapic_write(LAPIC_TIMER_DIVIDE, TIMER_DIVIDE_BY_16);
	lapic_write(LAPIC_LVT_TIMER, WAKE_VECTOR);	// one-shot, unmasked
	lapic_write(LAPIC_TIMER_INITIAL, count);	// starts it
	// sti takes effect after hlt has begun: a count that ran out meanwhile
	// still wakes it
	cpu::halt();	// sti; hlt; cli, counted
	lapic_write(LAPIC_TIMER_INITIAL, 0);	// stopped, if something else woke it
	lapic_write(LAPIC_LVT_TIMER, LVT_MASKED | WAKE_VECTOR);
	if ((flags & EFLAGS_IF) != 0) {
		asm volatile("sti" : : : "memory");
	}
}

QOS_CALL void handle_timer()
{
	timer_ticks = timer_ticks + 1;
	tick_functions::run_all();
	eoi();
}

QOS_CALL std::uint8_t route_isa_irq(const std::uint8_t irq)
{
	if (!mapped) {
		return 0;
	}
	std::uint32_t gsi = irq;
	std::uint16_t flags = 0;	// ISA default: edge, active high
	const auto &madt_found = madt();
	for (std::uint32_t i = 0; i < madt_found.override_count && i < acpi::MAX_OVERRIDES; ++i) {
		if (madt_found.overrides[i].irq == irq) {
			gsi = madt_found.overrides[i].gsi;
			flags = madt_found.overrides[i].flags;
		}
	}
	if (gsi < found_apic.gsi_base || gsi - found_apic.gsi_base >= found_apic.io_apic_inputs
		|| IO_APIC_FIRST_VECTOR + gsi > IO_APIC_LAST_VECTOR) {
		return 0;
	}
	const auto vector = static_cast<std::uint8_t>(IO_APIC_FIRST_VECTOR + gsi);
	std::uint32_t low = vector;	// fixed delivery, physical destination
	if ((flags & acpi::POLARITY_MASK) == acpi::POLARITY_LOW) {
		low |= REDIRECTION_ACTIVE_LOW;
	}
	if ((flags & acpi::TRIGGER_MASK) == acpi::TRIGGER_LEVEL) {
		low |= REDIRECTION_LEVEL;
	}
	const std::uint32_t input = gsi - found_apic.gsi_base;
	io_apic_write(IO_APIC_REDIRECTION + 2 * input + 1, std::uint32_t{found_apic.lapic_id} << 24);
	io_apic_write(IO_APIC_REDIRECTION + 2 * input, low);	// unmasked from here
	return vector;
}

QOS_CALL void eoi()
{
	lapic_write(LAPIC_EOI, 0);
}

QOS_CALL void send_self_interrupt(const std::uint8_t vector)
{
	lapic_write(LAPIC_ICR_LOW, ICR_SELF | ICR_DELIVERY_FIXED | vector);
	for (std::uint32_t i = 0; i < WAIT_LIMIT && (lapic_read(LAPIC_ICR_LOW) & ICR_PENDING) != 0; ++i) {
	}
}

namespace detail {

// Send ICR low to the processor with this APIC ID and wait until it went
void send_to(const std::uint8_t apic_id, const std::uint32_t low)
{
	lapic_write(LAPIC_ICR_HIGH, std::uint32_t{apic_id} << ICR_DESTINATION_SHIFT);
	lapic_write(LAPIC_ICR_LOW, low);
	for (std::uint32_t i = 0; i < WAIT_LIMIT && (lapic_read(LAPIC_ICR_LOW) & ICR_PENDING) != 0; ++i) {
	}
}

} // namespace detail

QOS_CALL void send_init(const std::uint8_t apic_id)
{
	detail::send_to(apic_id, ICR_DELIVERY_INIT | ICR_LEVEL_ASSERT);
}

QOS_CALL void send_startup(const std::uint8_t apic_id, const std::uint8_t vector)
{
	detail::send_to(apic_id, ICR_DELIVERY_STARTUP | ICR_LEVEL_ASSERT | vector);
}

QOS_CALL void send_ipi(const std::uint8_t apic_id, const std::uint8_t vector)
{
	detail::send_to(apic_id, ICR_DELIVERY_FIXED | vector);
}

QOS_CALL std::uint32_t take_error_status()
{
	lapic_write(LAPIC_ESR, 0);	// latches the errors into the register
	return lapic_read(LAPIC_ESR);
}

QOS_CALL bool self_test()
{
	if (!mapped) {
		return false;
	}
	const std::uint32_t before = self_tests;
	send_self_interrupt(SELF_TEST_VECTOR);
	asm volatile("sti");
	for (std::uint32_t i = 0; i < WAIT_LIMIT && self_tests == before; ++i) {
		asm volatile("pause");
	}
	asm volatile("cli");
	return self_tests != before;
}

QOS_CALL void handle_spurious()
{
	spurious_interrupts = spurious_interrupts + 1;
}

QOS_CALL void handle_error()
{
	error_status = take_error_status();
	errors = errors + 1;
	eoi();
}

QOS_CALL void handle_self_test()
{
	self_tests = self_tests + 1;
	eoi();
}

QOS_CALL std::uint32_t spurious_count()
{
	return spurious_interrupts;
}

QOS_CALL std::uint32_t error_count()
{
	return errors;
}

QOS_CALL std::uint32_t last_error_status()
{
	return error_status;
}

QOS_CALL std::uint32_t io_apic_read(const std::uint32_t index)
{
	if (!mapped) {
		return 0;
	}
	const auto registers = paging::IO_APIC_PAGE + (found_apic.io_apic_address & (paging::PAGE_SIZE - 1));
	poke<std::uint32_t>(registers + IOREGSEL, index);
	return peek<std::uint32_t>(registers + IOWIN);
}

QOS_CALL void io_apic_write(const std::uint32_t index, const std::uint32_t value)
{
	if (!mapped) {
		return;
	}
	const auto registers = paging::IO_APIC_PAGE + (found_apic.io_apic_address & (paging::PAGE_SIZE - 1));
	poke<std::uint32_t>(registers + IOREGSEL, index);
	poke<std::uint32_t>(registers + IOWIN, value);
}

QOS_CALL void print_status()
{
	using namespace std::literals;
	switch (found_apic.status) {
	case Status::READY:
		vga_print("APIC 0x"sv);
		vga_printhex(found_apic.lapic_address, 8);
		vga_print(" v0x"sv);
		vga_printhex(found_apic.lapic_version, 2);
		vga_print(", I/O APIC 0x"sv);
		vga_printhex(found_apic.io_apic_address, 8);
		vga_print(" v0x"sv);
		vga_printhex(found_apic.io_apic_version, 2);
		vga_print(" (0x"sv);
		vga_printhex(found_apic.io_apic_inputs, 2);
		vga_print(" inputs), 0x"sv);
		vga_printhex(found_madt.processor_count, 2);
		vga_println(found_madt.processor_count == 1 ? " CPU"sv : " CPUs"sv);
		return;
	case Status::NO_APIC:
		vga_print("APIC: none (CPUID)"sv);
		break;
	case Status::SWITCHED_OFF:
		vga_print("APIC: switched off (IA32_APIC_BASE)"sv);
		break;
	case Status::X2APIC_MODE:
		vga_print("APIC: in x2APIC mode (not supported yet)"sv);
		break;
	case Status::NO_MADT:
		vga_print("APIC: no ACPI MADT"sv);
		break;
	case Status::NO_IO_APIC:
		vga_print("APIC: no I/O APIC in the MADT"sv);
		break;
	case Status::NOT_PROBED:
		vga_print("APIC: not probed"sv);
		break;
	}
	vga_println(", interrupts stay off"sv);
}

} // namespace qos::apic
