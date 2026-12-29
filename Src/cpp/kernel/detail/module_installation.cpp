// Installing the modules at boot (see module_installation.h)
#include "module_installation.h"

#include "qos/kernel/files.h"
#include "qos/kernel/heap.h"
#include "qos/kernel/module.h"
#include "qos/kernel/programs.h"
#include "qos/kernel/signatures.h"
#include "qos/kernel/symbols.h"
#include "qos/memory.h"
#include "qos/modules/fs.h"
#include "qos/vga.h"

#include <cstdint>
#include <span>
#include <string_view>

using namespace std::literals;

namespace qos::kernel::detail {

enum class Install : std::uint8_t {
	INSTALLED,
	UNRESOLVED,	// imports something no installed module exports (yet)
	REFUSED,	// anything else: it will never install
};

// Load a module, check it, run its init() and register its exports. A
// module that is registered stays loaded (its symbols are permanent); one
// that is refused is unloaded again. For UNRESOLVED, unresolved names the
// import.
Install install_module(const std::span<const char> image, const qos::module_api::Environment &environment,
	qos::symbols::Unresolved &unresolved)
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
	if (info == nullptr || (info->init != nullptr && info->init(environment) != 0)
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
	bool is_reported;	// what is wrong with its signature, once (qos/kernel/signatures.h)

	std::string_view path_view() const { return {path, path_length}; }
};

std::span<const char> image_of(const ModuleFile &file)
{
	if (file.loaded != nullptr) {
		return {reinterpret_cast<const char *>(file.loaded->address), file.loaded->size};
	}
	return qos::files::read_whole(file.path_view());
}

// What of the module's file may be loaded: its content, if its signature
// is valid (or on a development image); empty if it is refused or can't
// be read
std::span<const char> loadable_image(ModuleFile &file)
{
	const auto image = image_of(file);
	if (image.empty()) {
		return image;
	}
	return qos::signatures::check_image(file.path_view(), image, file.is_reported).content;
}

// Install these, in rounds (each module's signature checked each time it
// is read): a module's imports must be installed before it,
// so one that imports from a module not installed yet is tried again after
// the others, until a round installs nothing more; what is left then is
// reported with its import. An unresolved import is found before module
// area is reserved, so the retries cost no address space.
void install_in_rounds(ModuleFile *modules, const std::uint32_t count, const qos::module_api::Environment &environment)
{
	qos::symbols::Unresolved unresolved;
	bool installed_any = true;
	while (installed_any) {
		installed_any = false;
		for (std::uint32_t i = 0; i < count; ++i) {
			if (!modules[i].pending) {
				continue;
			}
			const auto result = install_module(loadable_image(modules[i]), environment, unresolved);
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
			install_module(loadable_image(modules[i]), environment, unresolved);	// once more: the name of its import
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

void install_modules(const qos::BootInfo &boot_info, const qos::module_api::Environment &environment)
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
	install_in_rounds(loaded, loaded_count, environment);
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
		// ring 0 code only from the system's and the modules' clearances: a file a
		// program of another clearance made there isn't loaded
		if (is_module && entry.clearance > ::programs::CLEARANCE_MODULES) {
			vga_print("mods/"sv);
			vga_print(name);
			vga_println(": doesn't require clearance 0 or 1, not loaded"sv);
		}
		qos::heap::free(name_bytes);
		if (!is_module || entry.clearance > ::programs::CLEARANCE_MODULES) {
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
	install_in_rounds(modules, count, environment);
	give_back(modules, room);
	give_back(loaded, boot_info.file_count);
}

} // namespace qos::kernel::detail
