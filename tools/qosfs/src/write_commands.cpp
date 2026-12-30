// The commands that change an image, and format, which makes a new one.

#include "commands.h"

#include "error.h"
#include "file_system.h"
#include "host_file.h"
#include "path.h"

#include <algorithm>
#include <format>
#include <optional>
#include <print>
#include <vector>

namespace qosfs::write_commands::detail {

// A file entry to change: its table and its index in it. Throws Error if
// there is no such file, or if it is a core file and --force wasn't given.
struct FoundFile {
	FileTable table;
	std::size_t index = 0;

	FileEntry &entry() { return table.files[index]; }
};

std::optional<FoundFile> find_file(const FileSystem &fs, const Path &path)
{
	for (FileTable &table : fs.read_tables(fs.table_sector(path.directory))) {
		if (const auto index = table.find(path.name)) {
			return FoundFile{std::move(table), *index};
		}
	}
	return std::nullopt;
}

// A new entry in the first of the directory's tables with room, or in a new
// table (linked to the last one, on the image, already)
FoundFile new_file(FileSystem &fs, const Path &path, const Options &options)
{
	FileEntry entry;
	entry.name = path.name;
	auto tables = fs.read_tables(fs.table_sector(path.directory));
	for (FileTable &table : tables) {
		if (table.files.size() < MAX_FILES) {
			table.files.push_back(std::move(entry));
			const std::size_t index = table.files.size() - 1;
			return FoundFile{std::move(table), index};
		}
	}
	FileTable added;
	added.sector = fs.allocate(1, fs.used_sectors(), options.grow);
	fs.write_table(added);
	tables.back().next = added.sector;
	fs.write_table(tables.back());
	added.files.push_back(std::move(entry));
	return FoundFile{std::move(added), 0};
}

FoundFile find_changeable(const FileSystem &fs, const Path &path, const Options &options, std::string_view action)
{
	auto existing = find_file(fs, path);
	if (!existing) {
		throw Error(std::format("no file {}", path.text()));
	}
	FoundFile found = std::move(*existing);
	if (found.entry().core() && !options.force) {
		throw Error(std::format("{} is a core file (--force to {} it; the loaders expect it where it is)",
			path.text(), action));
	}
	return found;
}

// The place for new contents of `size` bytes: an existing entry stays
// where it is if the sectors they need there are free (its own, or
// nobody's); else the first free run (for an empty file: a free sector,
// where it starts growing).
void place(FileSystem &fs, const FileTable &table, std::size_t index, FileEntry &entry, std::uint32_t size,
	const Options &options)
{
	const std::uint32_t span = std::max<std::uint32_t>(1, sectors_for(size));
	const std::vector<bool> used = fs.used_sectors(Slot{table.sector, index});
	if (entry.sector != 0 && fs.image().contains(entry.sector, span)
		&& std::none_of(used.begin() + entry.sector, used.begin() + entry.sector + span, [](bool taken) { return taken; })) {
		return;
	}
	entry.sector = fs.allocate(span, used, options.grow);
}

// "1474560", "1440K" or "1M": a size in bytes, returned in sectors.
std::uint32_t parse_size(std::string_view text)
{
	std::uint64_t value = 0;
	std::size_t digits = 0;
	for (; digits < text.size() && text[digits] >= '0' && text[digits] <= '9' && value <= 0xFFFFFFFF; ++digits) {
		value = value * 10 + static_cast<std::uint64_t>(text[digits] - '0');
	}
	const std::string_view suffix = text.substr(digits);
	if (digits == 0 || !(suffix.empty() || suffix == "K" || suffix == "k" || suffix == "M" || suffix == "m")) {
		throw Error(std::format("size {}: a number of bytes, optionally with K or M", text));
	}
	if (suffix == "K" || suffix == "k") {
		value *= 1024;
	} else if (suffix == "M" || suffix == "m") {
		value *= 1024 * 1024;
	}
	if (value % SECTOR_SIZE != 0 || value / SECTOR_SIZE < SECTOR_ROOT || value / SECTOR_SIZE > MAX_SECTOR) {
		throw Error(std::format("size {}: a multiple of 512 bytes, {} to {} sectors", text, SECTOR_ROOT, MAX_SECTOR));
	}
	return static_cast<std::uint32_t>(value / SECTOR_SIZE);
}

} // namespace qosfs::write_commands::detail

using namespace qosfs::write_commands::detail;

namespace qosfs::write_commands::detail {

// A clearance number, 0 to CLEARANCE_LOWEST
std::uint8_t parse_clearance(const std::string &text)
{
	if (text.size() != 1 || text[0] < '0' || text[0] - '0' > CLEARANCE_LOWEST) {
		throw Error(std::format("clearance {}: a number from 0 to {}", text, CLEARANCE_LOWEST));
	}
	return static_cast<std::uint8_t>(text[0] - '0');
}

} // namespace qosfs::write_commands::detail

namespace qosfs {

int command_put(Image &image, const Arguments &args, const Options &options)
{
	std::uint8_t flags = 0;
	std::optional<std::uint8_t> clearance;
	Arguments rest;
	for (std::size_t i = 0; i < args.size(); ++i) {
		const std::string &argument = args[i];
		if (argument == "-x") {
			flags |= ATTR_EXECUTABLE;
		} else if (argument == "-m") {
			flags |= ATTR_MODULE;
		} else if ((argument == "-c" || argument == "-g") && i + 1 < args.size()) {
			clearance = write_commands::detail::parse_clearance(args[++i]);
		} else {
			rest.push_back(argument);
		}
	}
	if (rest.size() != 2) {
		usage_error("put [-x] [-m] [-c CLEARANCE] HOSTFILE PATH");
	}
	const std::vector<unsigned char> data = read_host_file(rest[0]);
	if (data.size() > MAX_FILE_SIZE) {
		throw Error(std::format("{}: {} bytes, a QOS file holds at most {}", rest[0], data.size(), MAX_FILE_SIZE));
	}
	const Path path = parse_path(rest[1]);
	check_name(path.name, NAME_LENGTH, "file");

	FileSystem fs(image);
	auto existing = write_commands::detail::find_file(fs, path);
	if (existing && existing->entry().core() && !options.force) {
		throw Error(std::format("{} is a core file (--force to replace it; the loaders expect it where it is)", path.text()));
	}
	FoundFile found = existing ? std::move(*existing) : new_file(fs, path, options);
	auto &[table, index] = found;

	FileEntry &entry = found.entry();
	place(fs, table, index, entry, static_cast<std::uint32_t>(data.size()), options);
	if (!entry.core()) {
		entry.attributes |= flags;
	}
	if (clearance) {
		entry.clearance = *clearance;
	}
	entry.size = static_cast<std::uint32_t>(data.size());
	fs.write_data(entry, data);
	fs.write_table(table);
	std::println("{}: {} bytes at sector {}, {} sectors", path.text(), entry.size, entry.sector, entry.span());
	return 0;
}

int command_rm(Image &image, const Arguments &args, const Options &options)
{
	if (args.empty()) {
		usage_error("rm PATH...");
	}
	FileSystem fs(image);
	for (const std::string &argument : args) {
		FoundFile found = find_changeable(fs, parse_path(argument), options, "remove");
		found.table.files.erase(found.table.files.begin() + static_cast<std::ptrdiff_t>(found.index));
		fs.write_table(found.table);
	}
	return 0;
}

int command_chmod(Image &image, const Arguments &args, const Options &options)
{
	// +x, -x (executable), +m, -m (module)
	const std::string mode = args.empty() ? std::string{} : args[0];
	if (args.size() < 2 || mode.size() != 2 || (mode[0] != '+' && mode[0] != '-') || (mode[1] != 'x' && mode[1] != 'm')) {
		usage_error("chmod +x|-x|+m|-m PATH...");
	}
	const std::uint8_t flag = mode[1] == 'x' ? ATTR_EXECUTABLE : ATTR_MODULE;
	const bool is_set = mode[0] == '+';
	FileSystem fs(image);
	for (std::size_t i = 1; i < args.size(); ++i) {
		FoundFile found = find_changeable(fs, parse_path(args[i]), options, "change");
		FileEntry &entry = found.entry();
		// A core file (0xFF) becomes a plain file with only the flag asked for.
		const std::uint8_t others = entry.core() ? 0 : static_cast<std::uint8_t>(entry.attributes & ~flag);
		entry.attributes = static_cast<std::uint8_t>(others | (is_set ? flag : 0));
		fs.write_table(found.table);
	}
	return 0;
}

int command_chclr(Image &image, const Arguments &args, const Options &options)
{
	if (args.size() < 2) {
		usage_error("chclr CLEARANCE PATH...");
	}
	const std::uint8_t clearance = write_commands::detail::parse_clearance(args[0]);
	FileSystem fs(image);
	for (std::size_t i = 1; i < args.size(); ++i) {
		FoundFile found = find_changeable(fs, parse_path(args[i]), options, "change");
		found.entry().clearance = clearance;
		fs.write_table(found.table);
	}
	return 0;
}

int command_mkdir(Image &image, const Arguments &args, const Options &options)
{
	if (args.empty()) {
		usage_error("mkdir NAME...");
	}
	FileSystem fs(image);
	for (const std::string &argument : args) {
		const std::string name(trim_slashes(argument));
		check_name(name, DIR_NAME_LENGTH, "directory");
		Vdir vdir = fs.read_vdir();
		if (vdir.find(name)) {
			throw Error(std::format("directory {} already exists", name));
		}
		if (vdir.directories.size() >= MAX_DIRECTORIES) {
			throw Error(std::format("the VDIR table is full ({} directories)", MAX_DIRECTORIES));
		}
		FileTable table;
		table.sector = fs.allocate(1, fs.used_sectors(), options.grow);
		fs.write_table(table);
		DirEntry entry;
		entry.name = name;
		entry.table_sector = table.sector;
		vdir.directories.push_back(std::move(entry));
		fs.write_vdir(vdir);
		std::println("{}: file table at sector {}", name, table.sector);
	}
	return 0;
}

int command_rmdir(Image &image, const Arguments &args, const Options &options)
{
	if (args.empty()) {
		usage_error("rmdir NAME...");
	}
	FileSystem fs(image);
	for (const std::string &argument : args) {
		const std::string_view name = trim_slashes(argument);
		Vdir vdir = fs.read_vdir();
		const auto index = vdir.find(name);
		if (!index) {
			throw Error(std::format("no directory {}", name));
		}
		std::size_t files = 0;
		for (const FileTable &table : fs.read_tables(vdir.directories[*index].table_sector)) {
			files += table.files.size();
		}
		if (files != 0 && !options.force) {
			throw Error(std::format("directory {} has {} files (--force removes them too)", name, files));
		}
		vdir.directories.erase(vdir.directories.begin() + static_cast<std::ptrdiff_t>(*index));
		fs.write_vdir(vdir);
	}
	return 0;
}

int command_format(const std::filesystem::path &path, const Arguments &args, const Options &options)
{
	if (args.size() > 1) {
		usage_error("format [SIZE]");
	}
	const std::uint32_t sectors = parse_size(args.empty() ? "1440K" : args[0]);
	if (std::filesystem::exists(path) && !options.force) {
		throw Error(std::format("{} exists (--force to overwrite it)", path.string()));
	}
	Image::create(path, sectors);
	std::println("{}: {} sectors, empty", path.string(), sectors);
	return 0;
}

} // namespace qosfs
