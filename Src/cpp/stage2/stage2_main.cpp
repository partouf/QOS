// Stage 2 main, called by corestg2.asm once segments, stack and sections are set up.
// Runs a few tests, then loads QKernel and jumps to it.
#include "qos/qos.h"
#include "qos/bios.h"
#include "qos/bios_disk.h"
#include "qos/boot_info.h"
#include "qos/cpuid.h"
#include "qos/qos_fs.h"
#include "qos/idt.h"
#include "qos/square.h"
#include "qos/memory.h"
#include "qos/vga.h"

#include <cstdint>
#include <string_view>

using namespace std::literals;

// Internal to this file
namespace qos::stage2::detail {

void print_yesno(const bool value)
{
	vga_print(value ? "yes"sv : "no"sv);
}

void print_ok(const bool ok)
{
	vga_println(ok ? "ok"sv : "FAILED"sv);
}

// The first blocks of the boot disk, read in one call. 20 blocks cross
// the end of track 0 (18 sectors), so BiosDisk has to split the read.
constexpr std::uint32_t TEST_BLOCKS = 20;
alignas(512) std::uint8_t test_buffer[TEST_BLOCKS * 512];

qos::BootInfo boot_info;	// in .bss, not on the stack: QKernel resets ESP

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

	vga_print("Memory map: "sv);
	vga_printhex(info.memory_map_count, 2);
	vga_println(" ranges"sv);
}

// The largest file the QOS format can describe (16-bit size field)
constexpr std::uint32_t QKERNEL_MAX_SIZE = 0xFFFF;

// Load QKernel to QKERNEL_ADDRESS and jump to it; returns only on failure
void start_kernel(qos::FileSystem &fs, const std::uint8_t boot_drive)
{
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

	read_memory_map(boot_info);
	boot_info.magic = qos::BootInfo::MAGIC;
	boot_info.size = sizeof(qos::BootInfo);
	boot_info.boot_drive = boot_drive;
	boot_info.vga_cursor = vga_cursor;
	boot_info.vga_attr = vga_attr;

	asm volatile("jmp %0" : : "r"(qos::QKERNEL_ADDRESS), "a"(&boot_info) : "memory");
	__builtin_unreachable();
}

void disk_test(const std::uint8_t boot_drive)
{
	qos::BiosDisk disk{boot_drive};

	vga_print("Disk 0x"sv);
	vga_printhex(boot_drive, 2);
	if (!disk.probe()) {
		vga_println(": no geometry"sv);
		return;
	}
	vga_print(": "sv);
	vga_printhex(disk.cylinders(), 4);
	vga_print(" cyl "sv);
	vga_printhex(disk.heads(), 2);
	vga_print(" heads "sv);
	vga_printhex(disk.sectors(), 2);
	vga_println(" sectors"sv);

	qos::BlockDevice &device = disk;
	vga_print("Read blocks 0..19: "sv);
	if (!device.read(0, TEST_BLOCKS, test_buffer)) {
		vga_println("FAILED"sv);
		return;
	}
	vga_println("ok"sv);

	vga_print("Boot signature: "sv);
	print_ok(test_buffer[510] == 0x55 && test_buffer[511] == 0xAA);

	// QCore2 starts at sector 8 = block 7, loaded at 0x0A00 (its .text
	// start is never changed at run time)
	qos::QosFs qos_fs{device};
	qos::FileSystem &fs = qos_fs;
	for (const auto path : {"QCore2"sv, "QCore"sv, "nofile"sv, "bin/QCore2"sv, "nodir/x"sv}) {
		vga_print("open "sv);
		vga_print(path);
		vga_print(": "sv);
		qos::FileSystem::File file;
		if (!fs.open(path, file)) {
			vga_println("not found"sv);
			continue;
		}
		vga_print("size "sv);
		vga_printhex(file.size, 4);
		if (path.ends_with("QCore2"sv)) {
			// loaded at 0x0A00; the start of its .text never changes at run time
			vga_print(", read + compare with memory: "sv);
			print_ok(fs.read(file, test_buffer)
				&& memcmp(test_buffer, reinterpret_cast<const void *>(0x0A00), file.size < 64 ? file.size : 64) == 0);
		} else {
			vga_putchar('\n');
		}
	}

	start_kernel(fs, boot_drive);
}

} // namespace qos::stage2::detail

using namespace qos::stage2::detail;

QOS_C_CALL void stage2_main(const std::uint8_t boot_drive)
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

	disk_test(boot_drive);
}
