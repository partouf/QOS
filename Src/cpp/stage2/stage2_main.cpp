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

constexpr std::uint32_t PAGE = 4096;

// Load the file at path to address and list it in boot_info; the address
// after it (on the next page), or address unchanged if it doesn't exist,
// doesn't fit or the table is full
std::uintptr_t load_boot_file(qos::storage::QosFs &fs, const std::string_view path, const std::uintptr_t address)
{
	qos::storage::FileSystem::File file;
	if (boot_info.file_count == qos::BootInfo::FILES_MAX || !fs.open(path, file) || address + file.size > qos::FILES_END
		|| !fs.read(file, reinterpret_cast<void *>(address))) {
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

// Load the files of qos::BOOT_FILES that exist ("directory/": every file
// in it), one after another from FILES_ADDRESS, each on a new page, and
// list them in boot_info
void load_boot_files(qos::storage::QosFs &fs)
{
	std::uintptr_t address = qos::FILES_ADDRESS;
	boot_info.file_count = 0;
	for (const auto path : qos::BOOT_FILES) {
		if (!path.ends_with('/')) {
			address = load_boot_file(fs, path, address);
			continue;
		}
		const auto directory = path.substr(0, path.size() - 1);
		qos::storage::fs::FileEntry file_entry;
		for (std::uint32_t index = 0; fs.file_entry(directory, index, file_entry); ++index) {
			char file_path[sizeof(qos::BootFile::path)];
			const auto name = file_entry.name_view();
			if (path.size() + name.size() > sizeof(file_path)) {
				continue;
			}
			memcpy(file_path, path.data(), path.size());
			memcpy(file_path + path.size(), name.data(), name.size());
			address = load_boot_file(fs, std::string_view{file_path, path.size() + name.size()}, address);
		}
	}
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

	load_boot_files(fs);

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
