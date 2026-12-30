// The commands that only read.

#include "commands.h"

#include "error.h"
#include "file_system.h"
#include "host_file.h"
#include "path.h"

#include <cstdio>
#include <format>
#include <print>

namespace qosfs::read_commands::detail {

std::string attribute_text(std::uint8_t attributes)
{
	if (attributes == ATTR_CORE) {
		return "core";
	}
	std::string text = (attributes & ATTR_EXECUTABLE) != 0 ? "x" : "-";
	if ((attributes & ATTR_MODULE) != 0) {
		text += "m";
	}
	const unsigned other = attributes & ~(ATTR_EXECUTABLE | ATTR_MODULE) & 0xFFu;
	if (other != 0) {
		text += std::format("+{:02X}", other);
	}
	return text;
}

void print_header()
{
	std::println("attr  grp  first   spn      size  name");
}

void print_file(const FileEntry &file)
{
	std::println("{:<5} {:>3} {:>6} {:>5} {:>9}  {}", attribute_text(file.attributes), file.clearance, file.sector, file.span(),
		file.size, file.name);
}

void print_directory(const DirEntry &directory)
{
	std::println("{:<5} {:>3} {:>6} {:>5} {:>9}  {}/", "dir", "-", directory.table_sector, 1, "-", directory.name);
}

// A directory's files; the root also lists the directories (as QOS's fs::entry does).
void print_table(const FileSystem &fs, std::string_view directory)
{
	for (const FileTable &table : fs.read_tables(fs.table_sector(directory))) {
		for (const FileEntry &file : table.files) {
			print_file(file);
		}
	}
	if (directory.empty()) {
		for (const DirEntry &entry : fs.read_vdir().directories) {
			print_directory(entry);
		}
	}
}

void print_section(const FileSystem &fs, std::string_view directory)
{
	std::println("{}:", directory.empty() ? "/" : directory);
	print_table(fs, directory);
}

FileEntry find_file(const FileSystem &fs, const Path &path)
{
	for (const FileTable &table : fs.read_tables(fs.table_sector(path.directory))) {
		if (const auto index = table.find(path.name)) {
			return table.files[*index];
		}
	}
	throw Error(std::format("no file {}", path.text()));
}

// One argument of ls: the root, a directory or a file. False if it doesn't exist.
bool list(const FileSystem &fs, std::string_view argument)
{
	const std::string_view path = trim_slashes(argument);
	if (path.empty() || (path.find('/') == std::string_view::npos && fs.read_vdir().find(path))) {
		print_section(fs, path);
		return true;
	}
	const Path file = parse_path(path);
	for (const FileTable &table : fs.read_tables(fs.table_sector(file.directory))) {
		if (const auto index = table.find(file.name)) {
			print_file(table.files[*index]);
			return true;
		}
	}
	return false;
}

} // namespace qosfs::read_commands::detail

using namespace qosfs::read_commands::detail;

namespace qosfs {

int command_ls(Image &image, const Arguments &args)
{
	const FileSystem fs(image);
	print_header();
	if (args.empty()) {
		print_section(fs, "");
		for (const DirEntry &directory : fs.read_vdir().directories) {
			std::println();
			print_section(fs, directory.name);
		}
		return 0;
	}
	int result = 0;
	for (const std::string &argument : args) {
		if (!list(fs, argument)) {
			std::fflush(stdout);
			std::println(stderr, "qosfs: no such file or directory: {}", argument);
			result = 1;
		}
	}
	return result;
}

int command_cat(Image &image, const Arguments &args)
{
	if (args.empty()) {
		usage_error("cat PATH...");
	}
	const FileSystem fs(image);
	for (const std::string &argument : args) {
		write_host_file("-", fs.read_data(find_file(fs, parse_path(argument))));
	}
	return 0;
}

int command_get(Image &image, const Arguments &args)
{
	if (args.empty() || args.size() > 2) {
		usage_error("get PATH [HOSTFILE]");
	}
	const FileSystem fs(image);
	const Path path = parse_path(args[0]);
	const std::vector<unsigned char> data = fs.read_data(find_file(fs, path));
	const std::string target = args.size() == 2 ? args[1] : path.name;
	write_host_file(target, data);
	if (target != "-") {
		std::println("{} -> {}: {} bytes", path.text(), target, data.size());
	}
	return 0;
}

int command_info(Image &image)
{
	const FileSystem fs(image);
	const auto tables = fs.all_tables();
	std::size_t files = 0;
	for (const auto &[name, table] : tables) {
		files += table.files.size();
	}
	const FreeSpace space = fs.free_space();
	const auto boot_sector = image.sector(SECTOR_BOOT);
	const bool bootable = boot_sector[510] == 0x55 && boot_sector[511] == 0xAA;

	std::println("image        {}", image.path().string());
	std::println("size         {} sectors ({} bytes)", image.sector_count(),
		static_cast<std::uint64_t>(image.sector_count()) * SECTOR_SIZE);
	std::println("boot sector  {}", bootable ? "yes (ends with 0xAA55)" : "no");
	std::println("directories  {} of {}, plus the root", fs.read_vdir().directories.size(), MAX_DIRECTORIES);
	std::println("files        {}", files);
	std::println("free         {} sectors ({} bytes), largest run {} sectors", space.sectors,
		static_cast<std::uint64_t>(space.sectors) * SECTOR_SIZE, space.largest_run);
	return 0;
}

} // namespace qosfs
