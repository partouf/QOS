// QKernel main, called by qkernel.asm with the BootInfo from stage 2
#include "qos/qos.h"
#include "qos/kernel/acpi.h"
#include "qos/kernel/apic.h"
#include "qos/kernel/keyboard.h"
#include "qos/abi/boot_info.h"
#include "qos/cpuid.h"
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
#include "qos/modules/channels.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/program.h"
#include "qos/kernel/symbols.h"
#include "qos/abi/syscall.h"
#include "qos/uart.h"
#include "qos/vga.h"

#include <cstdint>
#include <initializer_list>
#include <span>
#include <string_view>

using namespace std::literals;

// Internal to this file
namespace qos::kernel::detail {

constexpr std::uint32_t TIMER_HZ = 100;
static_assert(TIMER_HZ == 100, "the boot line says 100 Hz");

qos::BootInfo boot_info;	// own copy: stage 2's memory may be reused
qos::module_api::Environment module_environment;	// what modules' init() gets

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

// A file stage 2 brought along, by path; nullptr if it didn't
const qos::BootFile *boot_file(const std::string_view path)
{
	for (std::uint32_t i = 0; i < boot_info.file_count && i < qos::BootInfo::FILES_MAX; ++i) {
		if (boot_info.files[i].path_view() == path) {
			return &boot_info.files[i];
		}
	}
	return nullptr;
}

// Where a program's standard streams lead (module channels): a file path
// per channel, empty for the default (OUT and ERR: the screen, IN: nothing).
// The files must exist; append writes after what is there, otherwise over
// it from the start (the size doesn't shrink: fs can't truncate yet).
struct Redirect {
	std::string_view in = {};
	std::string_view out = {};
	std::string_view err = {};
	bool append = true;
};

// Connect the program's channels as redirect says (between load and run);
// false (and why printed) if one can't be connected
bool connect_channels(const std::string_view name, const qos::program::Program &program, const Redirect &redirect)
{
	if (redirect.in.empty() && redirect.out.empty() && redirect.err.empty()) {
		return true;
	}
	const auto connect_file = reinterpret_cast<decltype(channels::connect_file) *>(qos::symbols::function(
		qos::symbols::lookup("_ZN8channels12connect_fileEjjSt17basic_string_viewIcSt11char_traitsIcEEb"sv)));
	const std::string_view paths[channels::COUNT] = {redirect.in, redirect.out, redirect.err};
	constexpr std::string_view CHANNEL_NAMES[channels::COUNT] = {"in"sv, "out"sv, "err"sv};
	for (std::uint32_t channel = 0; channel < channels::COUNT; ++channel) {
		if (paths[channel].empty()) {
			continue;
		}
		if (connect_file == nullptr || !connect_file(program.number, channel, paths[channel], redirect.append)) {
			vga_print(name);
			vga_print(": can't lead "sv);
			vga_print(CHANNEL_NAMES[channel]);
			vga_print(" to "sv);
			vga_println(paths[channel]);
			return false;
		}
	}
	return true;
}

// Load the program name (a boot file) and run it in ring 3, with these
// arguments (copied onto its stack; the program also gets name) and its
// standard streams led where redirect says
void run_program(const std::string_view name, const std::initializer_list<std::string_view> arguments = {},
	const Redirect &redirect = {})
{
	const auto *file = boot_file(name);
	if (file == nullptr) {
		vga_print("No "sv);
		vga_println(name);
		return;
	}
	if (!file->executable) {
		vga_print(name);
		vga_println(": not executable"sv);
		return;
	}
	qos::program::Program program;
	qos::program::Failure failure;
	if (!qos::program::load(reinterpret_cast<const void *>(file->address), file->size, name,
		std::span<const std::string_view>{arguments.begin(), arguments.size()}, program, failure)) {
		if (failure.arguments_too_big) {
			vga_print(name);
			vga_println(": arguments too big"sv);
		} else if (!failure.unresolved_import().empty()) {
			vga_print(name);
			vga_print(": unresolved import "sv);
			vga_println(failure.unresolved_import());
		} else {
			vga_print(name);
			vga_println(": not a valid program"sv);
		}
		return;
	}
	if (!connect_channels(name, program, redirect)) {
		qos::program::unload(program);
		return;
	}
	vga_print("Running "sv);
	vga_print(name);
	vga_print(", entry 0x"sv);
	vga_printhex(program.entry, 8);
	vga_putchar('\n');
	const auto code = qos::program::run(program);
	qos::program::unload(program);
	vga_print(name);
	vga_print(" exited with 0x"sv);
	vga_printhex(code, 8);
	vga_putchar('\n');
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
Install install_module(const qos::BootFile &file, qos::symbols::Unresolved &unresolved)
{
	qos::module::Module module;
	unresolved.length = 0;
	if (!qos::module::load(reinterpret_cast<const void *>(file.address), file.size, module, unresolved)) {
		return unresolved.length != 0 ? Install::UNRESOLVED : Install::REFUSED;
	}
	const auto *info = qos::module::describe(module);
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

// Install every boot file in mods/ (stage 2 loads that whole directory).
// A module's imports must be installed before it: one that imports from a
// module not installed yet is tried again after the others, until a round
// installs nothing more; what is left then is reported with its import.
// An unresolved import is found before module area is reserved, so the
// retries cost no address space.
void install_modules()
{
	constexpr std::string_view MODULES_DIRECTORY = "mods/";
	bool pending[qos::BootInfo::FILES_MAX] = {};
	for (std::uint32_t i = 0; i < boot_info.file_count; ++i) {
		pending[i] = boot_info.files[i].path_view().starts_with(MODULES_DIRECTORY);
	}
	qos::symbols::Unresolved unresolved;
	bool installed_any = true;
	while (installed_any) {
		installed_any = false;
		for (std::uint32_t i = 0; i < boot_info.file_count; ++i) {
			if (!pending[i]) {
				continue;
			}
			const auto result = install_module(boot_info.files[i], unresolved);
			if (result == Install::UNRESOLVED) {
				continue;	// perhaps after the others
			}
			pending[i] = false;
			installed_any = installed_any || result == Install::INSTALLED;
			if (result == Install::REFUSED) {
				vga_print(boot_info.files[i].path_view());
				vga_println(": not installed"sv);
			}
		}
	}
	for (std::uint32_t i = 0; i < boot_info.file_count; ++i) {
		if (pending[i]) {
			install_module(boot_info.files[i], unresolved);	// once more: the name of its import
			vga_print(boot_info.files[i].path_view());
			vga_print(": not installed, unresolved import "sv);
			vga_println(unresolved.view());
		}
	}
}

// The ATA disks the module ata found, by calling its exports directly
// (ring 0 to ring 0: the registered function itself)
void print_disks()
{
	const auto sectors = reinterpret_cast<decltype(ata::sectors) *>(
		qos::symbols::function(qos::symbols::lookup("_ZN3ata7sectorsEj"sv)));
	const auto model = reinterpret_cast<decltype(ata::model) *>(
		qos::symbols::function(qos::symbols::lookup("_ZN3ata5modelEjSt4spanIcLj4294967295EE"sv)));
	if (sectors == nullptr || model == nullptr) {
		return;
	}
	constexpr std::string_view NAMES[] = {"primary master", "primary slave", "secondary master", "secondary slave"};
	for (std::uint32_t disk = 0; disk < 4; ++disk) {
		const auto sector_count = sectors(disk);
		if (sector_count == 0) {
			continue;
		}
		char model_name[40];
		const std::uint32_t length = model(disk, std::span<char>{model_name, sizeof(model_name)});
		vga_print("ATA "sv);
		vga_print(NAMES[disk]);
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

	qos::gdt::init();
	qos::idt::init();
	qos::pic::init();	// IRQs to 0x20-0x2F, all masked (Docs/APIC.md, milestone 2)
	qos::irq::init();
	qos::syscall::init();
	qos::symbols::init();
	qos::paging::init();
	qos::frames::init(boot_info);
	module_environment = qos::module_api::Environment{boot_info.files, boot_info.file_count};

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
	qos::apic::init();
	qos::apic::print_status();
	std::uint8_t keyboard_vector = 0;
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
		keyboard_vector = qos::keyboard::init();	// milestone 5
		if (keyboard_vector != 0) {
			vga_print("keyboard: IRQ 1 on vector 0x"sv);
			vga_printhex(keyboard_vector, 2);
			vga_putchar('\n');
		} else {
			vga_println("keyboard: IRQ 1 not routed"sv);
		}
	}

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
	install_modules();
	print_disks();
	run_program("bin/motd"sv);
	run_program("bin/ls"sv);
	vga_print("timer: 0x"sv);
	vga_printhex(qos::apic::ticks(), 8);
	vga_println(" ticks"sv);
	if (keyboard_vector != 0) {
		vga_println("Type: the keys show here"sv);
	}
}
