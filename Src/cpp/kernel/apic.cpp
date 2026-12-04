// The local APIC and the I/O APIC (see qos/kernel/apic.h)
#include "qos/kernel/apic.h"
#include "qos/kernel/acpi.h"
#include "qos/cpuid.h"
#include "qos/memory.h"
#include "qos/kernel/paging.h"
#include "qos/vga.h"

#include <cstdint>
#include <string_view>

// Internal to this file
namespace qos::apic::detail {

constexpr std::uint32_t MMIO = paging::WRITABLE | paging::CACHE_DISABLE | paging::WRITE_THROUGH;

// No member initialisers: zero, in .bss (status NOT_PROBED)
Info found_apic;
acpi::Madt found_madt;	// the MADT as init() read it
bool mapped;	// both register pages are mapped (only then are they read)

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

	paging::map(paging::LAPIC_PAGE, found_apic.lapic_address, MMIO);
	const auto &io = found_madt.io_apics[0];
	found_apic.io_apic_address = io.address;
	found_apic.gsi_base = io.gsi_base;
	paging::map(paging::IO_APIC_PAGE, io.address & ~(paging::PAGE_SIZE - 1), MMIO);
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

QOS_CALL std::uint32_t io_apic_read(const std::uint32_t index)
{
	if (!mapped) {
		return 0;
	}
	const auto registers = paging::IO_APIC_PAGE + (found_apic.io_apic_address & (paging::PAGE_SIZE - 1));
	poke<std::uint32_t>(registers + IOREGSEL, index);
	return peek<std::uint32_t>(registers + IOWIN);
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
