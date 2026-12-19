// QKernel main, called by qkernel.asm with the BootInfo from stage 2
#include "qos/qos.h"
#include "qos/kernel/device_interrupts.h"
#include "qos/kernel/forwarded_calls.h"
#include "qos/kernel/acpi.h"
#include "qos/kernel/apic.h"
#include "qos/kernel/keyboard.h"
#include "qos/kernel/screen.h"
#include "qos/kernel/files.h"
#include "qos/kernel/serial_port.h"
#include "qos/kernel/smp.h"
#include "qos/abi/boot_info.h"
#include "qos/cpuid.h"
#include "qos/kernel/clock.h"
#include "qos/kernel/cpu.h"
#include "qos/kernel/fpu.h"
#include "qos/kernel/divide.h"
#include "qos/kernel/debug.h"
#include "qos/kernel/modules.h"
#include "qos/kernel/programs.h"
#include "qos/kernel/events.h"
#include "qos/kernel/frames.h"
#include "qos/kernel/gdt.h"
#include "qos/kernel/irq.h"
#include "qos/kernel/pic.h"
#include "qos/idt.h"
#include "qos/kernel/kernel_layout.h"
#include "qos/kernel/module.h"
#include "qos/modules/ata.h"
#include "qos/modules/startup.h"
#include "qos/kernel/heap.h"
#include "qos/kernel/device_memory.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/program.h"
#include "qos/kernel/randomness.h"
#include "qos/kernel/symbols.h"
#include "qos/kernel/threads.h"
#include "qos/abi/syscall.h"
#include "qos/uart.h"
#include "qos/memory.h"
#include "qos/vga.h"

#include <cstdint>
#include <span>
#include <string_view>

using namespace std::literals;

// Internal to this file
namespace qos::kernel::detail {

constexpr std::uint32_t TIMER_HZ = 100;
static_assert(TIMER_HZ == 100, "the boot line says 100 Hz");

qos::BootInfo boot_info;	// own copy: stage 2's memory may be reused
qos::module_api::Environment module_environment;	// what modules' init() gets

// The boot disk in memory (memdisk), mapped at RAM_DISK_START for the
// module fs; nullptr for a real disk, or one too big for the window
std::uint8_t *map_ram_disk(const qos::BootInfo &info)
{
	constexpr std::uint32_t SECTOR = 512;
	const std::uint32_t in_page = info.ram_disk_address & (qos::paging::PAGE_SIZE - 1);	// memdisk doesn't promise a page
	const std::uint64_t size = in_page + std::uint64_t{info.ram_disk_sectors} * SECTOR;
	if (info.ram_disk_sectors == 0 || size > qos::paging::RAM_DISK_END - qos::paging::RAM_DISK_START) {
		return nullptr;
	}
	const std::uintptr_t first_frame = info.ram_disk_address - in_page;
	for (std::uint64_t offset = 0; offset < size; offset += qos::paging::PAGE_SIZE) {
		if (!qos::paging::map(qos::paging::RAM_DISK_START + offset, qos::frames::frame_at(first_frame + offset),
				qos::paging::WRITABLE | qos::paging::NO_EXECUTE)) {
			return nullptr;
		}
	}
	return reinterpret_cast<std::uint8_t *>(qos::paging::RAM_DISK_START + in_page);
}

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

enum class Install : std::uint8_t {
	INSTALLED,
	UNRESOLVED,	// imports something no installed module exports (yet)
	REFUSED,	// anything else: it will never install
};

// Load a module, check it, run its init() and register its exports. A
// module that is registered stays loaded (its symbols are permanent); one
// that is refused is unloaded again. For UNRESOLVED, unresolved names the
// import.
Install install_module(const std::span<const char> image, qos::symbols::Unresolved &unresolved)
{
	qos::module::Module module;
	unresolved.length = 0;
	if (image.empty() || !qos::module::load(image.data(), image.size(), module, unresolved)) {
		return unresolved.length != 0 ? Install::UNRESOLVED : Install::REFUSED;
	}
	qos::module::construct(module);
	const auto *info = qos::module::describe(module);
	if (info != nullptr && !qos::symbols::can_register(*info)) {
		vga_print(info->name.view());
		vga_println(": no room for its exports, or its name is taken"sv);
		qos::module::unload(module);
		return Install::REFUSED;
	}
	if (info == nullptr || (info->init != nullptr && info->init(module_environment) != 0)
		|| !qos::symbols::register_module(*info, module.base, module.size)) {
		qos::module::unload(module);
		return Install::REFUSED;
	}
	vga_print(info->name.view());
	vga_print(" at 0x"sv);
	vga_printhex(module.base, 8);
	vga_print(", "sv);
	vga_printhex(info->export_count, 2);
	vga_println(" exports registered"sv);
	return Install::INSTALLED;
}

// A module file to install: its path; where its image comes from: memory
// (what stage 2 loaded) or the disk (through the module fs)
struct ModuleFile {
	char *path;	// on the kernel heap, as long as it is (set_path); given back once the modules are in
	std::uint32_t path_length;
	const qos::BootFile *loaded;	// nullptr: read it from the disk
	bool pending;

	std::string_view path_view() const { return {path, path_length}; }
};

std::span<const char> image_of(const ModuleFile &file)
{
	if (file.loaded != nullptr) {
		return {reinterpret_cast<const char *>(file.loaded->address), file.loaded->size};
	}
	return qos::files::read_whole(file.path_view());
}

// Install these, in rounds: a module's imports must be installed before it,
// so one that imports from a module not installed yet is tried again after
// the others, until a round installs nothing more; what is left then is
// reported with its import. An unresolved import is found before module
// area is reserved, so the retries cost no address space.
// "randomness: seeded from HPET jitter and RDSEED/RDRAND", or why not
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

void install_in_rounds(ModuleFile *modules, const std::uint32_t count)
{
	qos::symbols::Unresolved unresolved;
	bool installed_any = true;
	while (installed_any) {
		installed_any = false;
		for (std::uint32_t i = 0; i < count; ++i) {
			if (!modules[i].pending) {
				continue;
			}
			const auto result = install_module(image_of(modules[i]), unresolved);
			if (result == Install::UNRESOLVED) {
				continue;	// perhaps after the others
			}
			modules[i].pending = false;
			installed_any = installed_any || result == Install::INSTALLED;
			if (result == Install::REFUSED) {
				vga_print(modules[i].path_view());
				vga_println(": not installed"sv);
			}
		}
	}
	for (std::uint32_t i = 0; i < count; ++i) {
		if (modules[i].pending) {
			install_module(image_of(modules[i]), unresolved);	// once more: the name of its import
			vga_print(modules[i].path_view());
			vga_print(": not installed, unresolved import "sv);
			vga_println(unresolved.view());
		}
	}
}

bool set_path(ModuleFile &file, const std::string_view directory, const std::string_view name)
{
	qos::heap::free(file.path);
	file.path = static_cast<char *>(qos::heap::allocate(static_cast<std::uint32_t>(directory.size() + name.size())));
	file.path_length = 0;
	if (file.path == nullptr) {
		return false;
	}
	memcpy(file.path, directory.data(), directory.size());
	memcpy(file.path + directory.size(), name.data(), name.size());
	file.path_length = directory.size() + name.size();
	return true;
}

// First the modules stage 2 loaded (mods/pci, mods/ata and mods/fs: what it
// takes to read the disk), then every other file of mods/ on the disk
// marked a module (fs::MODULE: the QOS format's ATTR_MODULE, FAT's SYSTEM),
// through fs
// A list of room module files, none set yet; nullptr if the heap has no room
ModuleFile *make_list(const std::uint32_t room)
{
	auto *const files = static_cast<ModuleFile *>(qos::heap::allocate(room * static_cast<std::uint32_t>(sizeof(ModuleFile))));
	for (std::uint32_t i = 0; files != nullptr && i < room; ++i) {
		files[i] = ModuleFile{};
	}
	return files;
}

void give_back(ModuleFile *files, const std::uint32_t room)
{
	for (std::uint32_t i = 0; files != nullptr && i < room; ++i) {
		qos::heap::free(files[i].path);
	}
	qos::heap::free(files);
}

void install_modules()
{
	constexpr std::string_view MODULES_DIRECTORY = "mods/";
	// those stage 2 loaded: room for each of its files
	auto *const loaded = make_list(boot_info.file_count);
	if (loaded == nullptr) {
		vga_println("No memory for the list of modules: none installed"sv);
		return;
	}
	std::uint32_t loaded_count = 0;
	for (std::uint32_t i = 0; i < boot_info.file_count; ++i) {
		const auto path = boot_info.files[i].path_view();
		if (path.starts_with(MODULES_DIRECTORY)) {
			auto &file = loaded[loaded_count++];
			set_path(file, path, ""sv);
			file.loaded = &boot_info.files[i];
			file.pending = true;
		}
	}
	install_in_rounds(loaded, loaded_count);
	if (!qos::files::available()) {
		vga_println("No fs (mods/fs): no modules or programs from the disk"sv);
		give_back(loaded, boot_info.file_count);
		return;
	}

	// then mods/ on the disk, now that fs is in: room for each of its entries
	::fs::Entry entry;
	std::uint32_t room = 0;
	while (qos::files::entry("mods"sv, room, entry, {})) {
		++room;
	}
	auto *const modules = make_list(room);
	std::uint32_t count = 0;
	for (std::uint32_t index = 0; modules != nullptr && count < room && qos::files::entry("mods"sv, index, entry, {}); ++index) {
		// its name, as long as it is
		const auto length = entry.name_length;
		auto *const name_bytes = static_cast<char *>(qos::heap::allocate(length));
		if (name_bytes == nullptr || !qos::files::entry("mods"sv, index, entry, {name_bytes, length})) {
			qos::heap::free(name_bytes);
			continue;
		}
		const std::string_view name{name_bytes, length < entry.name_length ? length : entry.name_length};
		auto &file = modules[count];
		const bool is_module = entry.type == ::fs::Type::REGULAR && (entry.flags & ::fs::MODULE) != 0
			&& set_path(file, MODULES_DIRECTORY, name);
		// ring 0 code only from the system's and the modules' groups: a file a
		// program of another group made there isn't loaded
		if (is_module && entry.group > ::programs::GROUP_MODULES) {
			vga_print("mods/"sv);
			vga_print(name);
			vga_println(": not of group 0 or 1, not loaded"sv);
		}
		qos::heap::free(name_bytes);
		if (!is_module || entry.group > ::programs::GROUP_MODULES) {
			continue;
		}
		bool already = false;
		for (std::uint32_t i = 0; i < loaded_count; ++i) {
			already = already || loaded[i].path_view() == file.path_view();
		}
		if (!already) {
			file.loaded = nullptr;
			file.pending = true;
			++count;
		}
	}
	install_in_rounds(modules, count);
	give_back(modules, room);
	give_back(loaded, boot_info.file_count);
}

// The timer's ticks and the clocks, once the boot sequence is started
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

// The boot sequence: the module startup's export startup::run() (a direct
// ring 0 call), if a module exports it
void run_startup()
{
	const auto run = qos::symbols::find_export<startup::run>();
	if (run == nullptr) {
		vga_println("No startup::run (mods/startup): no programs to run"sv);
		return;
	}
	run();
}

// The ATA disks the module ata found, by calling its exports directly
// (ring 0 to ring 0: the registered function itself)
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
	qos::uart::init();	// the screen output also goes to COM1 again
	qos::serial_port::init();	// through a buffer, under the port's own lock

	qos::gdt::prepare(qos::cpu::get(0).gdt, 0);
	qos::gdt::load(qos::cpu::get(0).gdt);
#if defined(__x86_64__)
	qos::syscall::prepare_core(reinterpret_cast<std::uintptr_t>(&qos::cpu::get(0).gdt.tss));
#endif
	qos::idt::init();
	qos::fpu::init();
	qos::pic::init();	// IRQs to 0x20-0x2F, all masked (Docs/APIC.md, milestone 2)
	qos::irq::init();
	qos::syscall::init();
	qos::symbols::init();
	qos::paging::init();
	qos::paging::init_attributes();
	qos::frames::init(boot_info);
	qos::device_memory::init(boot_info);
	qos::frames::init_high(boot_info);
	module_environment = qos::module_api::Environment{boot_info.files, boot_info.file_count, &qos::serial_port::lock(),
		map_ram_disk(boot_info), boot_info.ram_disk_sectors};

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
	qos::clock::init();	// before the APs start: they only read it
	qos::apic::init();
	qos::apic::print_status();
	if (qos::apic::enable()) {	// Docs/APIC.md, milestone 3
		vga_println(qos::apic::self_test() ? "APIC: enabled, self-test ok"sv : "APIC: enabled, self-test FAILED"sv);
		// Docs/APIC.md, milestone 4: interrupts on in the kernel from here
		// (programs still run with them off); the handler only counts
		if (qos::apic::start_timer(TIMER_HZ)) {
			asm volatile("sti");
			vga_print("timer: 100 Hz, LAPIC count 0x"sv);
			vga_printhex(qos::apic::timer_count_per_tick(), 8);
			vga_println(" per tick"sv);
		} else {
			vga_println("timer: not started (no PIT?)"sv);
		}
		const auto keyboard_vector = qos::keyboard::init();	// milestone 5: publishes on keyboard::TOPIC
		if (keyboard_vector != 0) {
			vga_print("keyboard: IRQ 1 on vector 0x"sv);
			vga_printhex(keyboard_vector, 2);
			vga_putchar('\n');
		} else {
			vga_println("keyboard: IRQ 1 not routed"sv);
		}
		qos::smp::start_application_processors();	// Docs/SMP.md, milestone 1
		qos::smp::print_status();
	}
	print_randomness(qos::randomness::init());	// Docs/Random.md: the HPET started, about 18 ms

	if (!qos::events::register_exports()) {
		vga_println("events: exports not registered"sv);
	}
	if (!qos::debug::register_exports()) {
		vga_println("debug: exports not registered"sv);
	}
	if (!qos::programs::register_exports()) {
		vga_println("programs: exports not registered"sv);
	}
	if (!qos::modules::register_exports()) {
		vga_println("modules: exports not registered"sv);
	}
	if (!qos::acpi::register_exports()) {
		vga_println("acpi: exports not registered"sv);
	}
	if (!qos::heap::register_exports()) {
		vga_println("memory: exports not registered"sv);
	}
	if (!qos::clock::register_exports()) {
		vga_println("uptime: exports not registered"sv);
	}
	if (!qos::cpu::register_exports()) {
		vga_println("cpus: exports not registered"sv);
	}
	if (!qos::randomness::register_exports()) {
		vga_println("randomness: exports not registered"sv);
	}
	if (!qos::keyboard::register_exports()) {
		vga_println("keyboard: exports not registered"sv);
	}
	if (!qos::threads::register_exports()) {
		vga_println("threads: exports not registered"sv);
	}
	if (!qos::device_interrupts::register_exports()) {
		vga_println("interrupts: exports not registered"sv);
	}
	install_modules();
	qos::screen::attach_terminals();	// the module channels' terminals take the screen
	print_disks();
	run_startup();
	print_clock();
	qos::forwarded_calls::serve_forever();	// the programs' system calls, from now on
}
