// Stage 2 main, called by corestg2.asm once segments, stack and sections are set up.
// Loads QKernel from the boot disk, collects the memory map and jumps to QKernel.
#include "qos/qos.h"
#include "qos/boot/bios.h"
#include "qos/boot/bios_disk.h"
#include "qos/abi/boot_info.h"
#include "qos/idt.h"
#include "qos/memory.h"
#include "qos/storage/qos_fs.h"
#include "qos/uart.h"
#include "qos/vga.h"

#include <cstdint>
#include <string_view>

using namespace std::literals;

namespace qos::stage2::detail {

qos::BootInfo boot_info;	// in .bss, not on the stack: QKernel resets ESP

// QKernel runs from 1MB, below the boot files at 2MB (its .bss too:
// qkernel.ld checks that)
constexpr std::uint32_t QKERNEL_MAX_SIZE = qos::FILES_ADDRESS - qos::QKERNEL_ADDRESS;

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

// Whether the boot drive is memdisk's (Syslinux; GRUB starts it with
// linux16 and the image with initrd16): its installation check
// (memdisk.txt), INT 13h AH = 08h with "MEMDISK?" in the upper halves of
// EAX, ECX, EDX and EBX, answers "!MEMDISK" there, and ES:DI points to its
// info: the image's physical address at +4, its size in sectors at +8. The
// image is in memory as a whole, marked reserved in the memory map.
void find_ram_disk(const std::uint8_t boot_drive, qos::BootInfo &info)
{
	qos::bios::Regs regs{};
	regs.eax = 0x454D0800;	// "ME", AH = 08h
	regs.ecx = 0x444D0000;	// "MD"
	regs.edx = 0x53490000 | boot_drive;	// "IS", DL the drive
	regs.ebx = 0x3F4B0000;	// "K?"
	bios_interrupt(0x13, &regs);
	if ((regs.eax >> 16) != 0x4D21 || (regs.ecx >> 16) != 0x4D45 || (regs.edx >> 16) != 0x4944
		|| (regs.ebx >> 16) != 0x4B53) {
		return;	// a real disk
	}
	const std::uintptr_t mdi = std::uintptr_t{regs.es} * 16 + (regs.edi & 0xFFFF);
	info.ram_disk_address = qos::memory_loc<std::uint32_t>(mdi + 4);
	info.ram_disk_sectors = qos::memory_loc<std::uint32_t>(mdi + 8);
	vga_print("Boot disk in memory (memdisk) at 0x"sv);
	vga_printhex(info.ram_disk_address, 8);
	vga_print(", 0x"sv);
	vga_printhex(info.ram_disk_sectors, 8);
	vga_println(" sectors"sv);
}

constexpr std::uint32_t PAGE = 4096;

// Load the file at path to address and list it in boot_info; the address
// after it (on the next page), or address unchanged if it doesn't exist,
// belongs to a clearance above highest_clearance, doesn't fit or the table is full
std::uintptr_t load_boot_file(qos::storage::QosFs &fs, const std::string_view path, const std::uintptr_t address,
	const std::uint8_t highest_clearance)
{
	qos::storage::FileSystem::File file;
	if (boot_info.file_count == qos::BootInfo::FILES_MAX || !fs.open(path, file) || file.clearance > highest_clearance
		|| address + file.size > qos::FILES_END || !fs.read(file, reinterpret_cast<void *>(address))) {
		return address;
	}
	auto &entry = boot_info.files[boot_info.file_count++];
	memcpy(entry.path, path.data(), path.size() < sizeof(entry.path) ? path.size() : sizeof(entry.path));
	entry.address = address;
	entry.size = file.size;
	entry.executable = file.executable;

	vga_print("Loading "sv);
	vga_print(path);
	vga_print(": "sv);
	vga_printhex(file.size, 4);
	vga_println(" bytes"sv);
	return address + (file.size + PAGE - 1) / PAGE * PAGE;
}

// Load QKernel to QKERNEL_ADDRESS and jump to it; returns only on failure
void start_kernel(const std::uint8_t boot_drive)
{
	qos::bios::Disk disk{boot_drive};
	if (!disk.probe()) {
		vga_println("Boot disk: no geometry from the BIOS"sv);
		return;
	}
	qos::storage::QosFs fs{disk};

	vga_print("Loading QKernel: "sv);
	qos::storage::FileSystem::File file;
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

	// The modules it takes to read the disk (pci: ata finds AHCI
	// controllers through it), of the system's or the modules' clearance;
	// QKernel loads everything else through them. And the keys QKernel
	// checks their signatures with, only of the system's clearance
	// (Docs/Signing.md).
	constexpr std::uint8_t CLEARANCE_SYSTEM = 0;
	constexpr std::uint8_t CLEARANCE_MODULES = 1;
	boot_info.file_count = 0;
	auto address = qos::FILES_ADDRESS;
	address = load_boot_file(fs, "mods/pci"sv, address, CLEARANCE_MODULES);
	address = load_boot_file(fs, "mods/ata"sv, address, CLEARANCE_MODULES);
	address = load_boot_file(fs, "mods/nvme"sv, address, CLEARANCE_MODULES);	// a package: may be missing
	address = load_boot_file(fs, "mods/fs"sv, address, CLEARANCE_MODULES);
	load_boot_file(fs, "etc/trusted_keys"sv, address, CLEARANCE_SYSTEM);

	find_ram_disk(boot_drive, boot_info);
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
	qos::uart::init();	// from here on, the screen output also goes to COM1
	qos::idt::init();
	start_kernel(boot_drive);
	// only reached when loading QKernel failed: corestg2.asm halts
}
