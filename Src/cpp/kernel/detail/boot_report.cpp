// QKernel's boot lines (see boot_report.h)
#include "boot_report.h"

#include "qos/cpuid.h"
#include "qos/kernel/apic.h"
#include "qos/kernel/clock.h"
#include "qos/kernel/divide.h"
#include "qos/kernel/frames.h"
#include "qos/kernel/jitter.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/screen.h"
#include "qos/kernel/symbols.h"
#include "qos/modules/ata.h"
#include "qos/vga.h"

#include <cstdint>
#include <span>
#include <string_view>

using namespace std::literals;

namespace qos::kernel::detail {

void print_yesno(const bool value)
{
	vga_print(value ? "yes"sv : "no"sv);
}

void print_cpu()
{
	const auto cpu = qos::cpuid::detect();
	vga_print("CPU: PAE "sv);
	print_yesno(cpu.has_edx(qos::cpuid::EDX_PAE));
	vga_print(", NX "sv);
	print_yesno(cpu.has_ext_edx(qos::cpuid::EXT_EDX_NX));
	vga_print("; paging "sv);
#if defined(__x86_64__)
	vga_print(qos::paging::no_execute() ? "4 levels (long mode) with NX"sv : "4 levels (long mode) without NX"sv);
#else
	vga_print(qos::paging::PAE ? (qos::paging::no_execute() ? "PAE with NX"sv : "PAE without NX"sv) : "classic"sv);
#endif
	vga_putchar('\n');
}

void print_memory(const qos::BootInfo &boot_info)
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

void print_randomness(const qos::randomness::Seeded seeded)
{
	using qos::jitter::Harvest;
	if (!seeded.is_seeded()) {
		vga_print("randomness: not seeded ("sv);
		vga_print(seeded.jitter == Harvest::NO_HPET ? "no HPET"sv
			: seeded.jitter == Harvest::STUCK ? "the HPET doesn't count"sv : "too little jitter"sv);
		vga_println(", no RDSEED/RDRAND): no random bytes"sv);
		return;
	}
	vga_print("randomness: seeded from "sv);
	vga_print(seeded.jitter == Harvest::SEEDED ? "HPET jitter"sv : ""sv);
	vga_print(seeded.jitter == Harvest::SEEDED && seeded.hardware ? " and "sv : ""sv);
	vga_println(seeded.hardware ? "RDSEED/RDRAND"sv : ""sv);
}

void print_disks()
{
	const auto sectors = qos::symbols::find_export<ata::sectors>();
	const auto model = qos::symbols::find_export<ata::model>();
	if (sectors == nullptr || model == nullptr) {
		return;
	}
	constexpr std::string_view IDE_NAMES[] = {"primary master", "primary slave", "secondary master", "secondary slave"};
	static_assert(sizeof(IDE_NAMES) / sizeof(IDE_NAMES[0]) == ata::FIRST_AHCI_DISK);
	for (std::uint32_t disk = 0; disk < ata::DISKS; ++disk) {
		const auto sector_count = sectors(static_cast<ata::Disk>(disk));
		if (sector_count == 0) {
			continue;
		}
		char model_name[40];
		const std::uint32_t length = model(static_cast<ata::Disk>(disk), std::span<char>{model_name, sizeof(model_name)});
		if (disk < ata::FIRST_AHCI_DISK) {
			vga_print("ATA "sv);
			vga_print(IDE_NAMES[disk]);
		} else {
			vga_print("AHCI disk 0x"sv);
			vga_printhex(disk, 2);
		}
		vga_print(": "sv);
		vga_print(std::string_view{model_name, length < sizeof(model_name) ? length : sizeof(model_name)});
		vga_print(", 0x"sv);
		vga_printhex(sector_count, 8);
		vga_println(" sectors"sv);
	}
}

void print_clock()
{
	const qos::screen::Line line;	// the programs it started print meanwhile
	vga_print("timer: 0x"sv);
	vga_printhex(qos::apic::ticks(), 8);
	vga_print(" ticks, clock 0x"sv);
	vga_printhex(static_cast<std::uint32_t>(qos::divide::u64_by_u32(qos::clock::monotonic(), 1000000)), 8);
	vga_print(" ms, "sv);
	qos::clock::print_utc(qos::clock::utc());
	vga_putchar('\n');
}

} // namespace qos::kernel::detail
