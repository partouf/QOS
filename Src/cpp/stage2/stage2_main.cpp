// Stage 2 main, called by corestg2.asm once segments, stack and sections are set up.
// Loads QKernel from the boot disk, collects the memory map and jumps to QKernel.
#include "qos/qos.h"
#include "qos/bios.h"
#include "qos/bios_disk.h"
#include "qos/boot_info.h"
#include "qos/idt.h"
#include "qos/qos_fs.h"
#include "qos/vga.h"

#include <cstdint>
#include <string_view>

using namespace std::literals;

// Internal to this file
namespace qos::stage2::detail {

qos::BootInfo boot_info;	// in .bss, not on the stack: QKernel resets ESP

// The largest file the QOS format can describe (16-bit size field)
constexpr std::uint32_t QKERNEL_MAX_SIZE = 0xFFFF;

// Ask the BIOS for the physical memory map (INT 15h, EAX = E820h): one
// range per call, EBX carries the position from call to call and is 0
// after the last one. The BIOS writes straight into boot_info, which is
// in .bss below 64KB, so ES = 0 and DI = its address.
void read_memory_map(qos::BootInfo &info)
{
	constexpr std::uint32_t SMAP = 0x534D4150;	// 'SMAP'
	std::uint32_t next = 0;
	info.memory_map_count = 0;
	do {
		auto &range = info.memory_map[info.memory_map_count];
		qos::bios::Regs regs{};
		regs.eax = 0xE820;
		regs.edx = SMAP;
		regs.ebx = next;
		regs.ecx = sizeof(qos::MemoryRange);
		regs.edi = reinterpret_cast<std::uintptr_t>(&range);
		bios_interrupt(0x15, &regs);
		if (regs.carry() || regs.eax != SMAP) {
			break;	// unsupported, or past the end on some BIOSes
		}
		if (range.length != 0) {
			++info.memory_map_count;
		}
		next = regs.ebx;
	} while (next != 0 && info.memory_map_count < qos::BootInfo::MEMORY_MAP_MAX);
}

// Load QKernel to QKERNEL_ADDRESS and jump to it; returns only on failure
void start_kernel(const std::uint8_t boot_drive)
{
	qos::BiosDisk disk{boot_drive};
	if (!disk.probe()) {
		vga_println("Boot disk: no geometry from the BIOS"sv);
		return;
	}
	qos::QosFs fs{disk};

	vga_print("Loading QKernel: "sv);
	qos::FileSystem::File file;
	if (!fs.open("QKernel"sv, file)) {
		vga_println("not found"sv);
		return;
	}
	if (file.size > QKERNEL_MAX_SIZE || !fs.read(file, reinterpret_cast<void *>(qos::QKERNEL_ADDRESS))) {
		vga_println("read failed"sv);
		return;
	}
	vga_printhex(file.size, 4);
	vga_println(" bytes"sv);

	// the program file, if there is one: QKernel runs it
	boot_info.program_address = qos::PROGRAM_ADDRESS;
	boot_info.program_size = 0;
	if (fs.open("Hello"sv, file) && file.size <= QKERNEL_MAX_SIZE
		&& fs.read(file, reinterpret_cast<void *>(qos::PROGRAM_ADDRESS))) {
		boot_info.program_size = file.size;
		vga_print("Loading Hello: "sv);
		vga_printhex(file.size, 4);
		vga_println(" bytes"sv);
	}

	read_memory_map(boot_info);
	boot_info.magic = qos::BootInfo::MAGIC;
	boot_info.size = sizeof(qos::BootInfo);
	boot_info.boot_drive = boot_drive;
	boot_info.vga_cursor = vga_cursor;
	boot_info.vga_attr = vga_attr;

	asm volatile("jmp %0" : : "r"(qos::QKERNEL_ADDRESS), "a"(&boot_info) : "memory");
	__builtin_unreachable();
}

} // namespace qos::stage2::detail

using namespace qos::stage2::detail;

QOS_C_CALL void stage2_main(const std::uint8_t boot_drive)
{
	vga_init();
	qos::idt::init();
	start_kernel(boot_drive);
	// only reached when loading QKernel failed: corestg2.asm halts
}
