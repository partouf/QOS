// check: the consistency of an image's tables. Reads the count bytes
// itself before decoding, so a broken table is reported, not thrown.

#include "commands.h"

#include "file_system.h"
#include "path.h"

#include <algorithm>
#include <format>
#include <print>
#include <set>
#include <utility>

namespace qosfs::check_command::detail {

class Checker {
public:
	explicit Checker(const Image &image) : image_(image), owner_(MAX_SECTOR + 1), owner_core_(MAX_SECTOR + 1, false) {}

	void error(const std::string &message)
	{
		std::println("error: {}", message);
		++errors_;
	}

	void note(const std::string &message) { std::println("note:  {}", message); }

	int errors() const { return errors_; }

	// Records that `name` uses sectors first..first+count-1 and reports
	// overlaps, once per pair; two core files overlapping is only a note
	// (LNK_BootSct_, left over from 2004, covers QCore and part of QCore2).
	void claim(std::uint32_t first, std::uint32_t count, const std::string &name, bool core)
	{
		for (std::uint32_t s = first; s < first + count && s <= MAX_SECTOR; ++s) {
			if (owner_[s].empty()) {
				owner_[s] = name;
				owner_core_[s] = core;
				continue;
			}
			if (!reported_.emplace(owner_[s], name).second) {
				continue;
			}
			const std::string message = std::format("{} and {} share sector {}", owner_[s], name, s);
			if (core && owner_core_[s]) {
				note("core files " + message);
			} else {
				error(message);
			}
		}
	}

	void check_file(const FileEntry &file, const std::string &path)
	{
		if (file.name.empty()) {
			error(std::format("a file without a name: {}", path));
		}
		if (file.sector == 0) {
			error(std::format("{}: first sector 0", path));
			return;
		}
		if (file.size > file.span * SECTOR_SIZE) {
			error(std::format("{}: {} bytes don't fit in {} sectors", path, file.size, file.span));
		}
		if (!image_.contains(file.sector, std::max<std::uint32_t>(file.span, 1))) {
			error(std::format("{}: sectors {}..{} are outside the image ({} sectors)", path, file.sector,
				file.sector + file.span - 1, image_.sector_count()));
		}
		if (file.offset != 0) {
			note(std::format("{}: offset {} (always 0 so far)", path, file.offset));
		}
		claim(file.sector, file.span, path, file.core());
	}

private:
	const Image &image_;
	std::vector<std::string> owner_;
	std::vector<bool> owner_core_;
	std::set<std::pair<std::string, std::string>> reported_;
	int errors_ = 0;
};

} // namespace qosfs::check_command::detail

using namespace qosfs::check_command::detail;

namespace qosfs {

int command_check(Image &image)
{
	const FileSystem fs(image);
	Checker checker(image);
	checker.claim(SECTOR_BOOT, 1, "the boot sector", false);
	checker.claim(SECTOR_VDIR, 1, "the VDIR table", false);
	checker.claim(SECTOR_ROOT, 1, "the root table", false);

	const std::uint8_t directory_count = table_count(image.sector(SECTOR_VDIR));
	if (directory_count > MAX_DIRECTORIES) {
		checker.error(std::format("VDIR table: {} directories, at most {}", directory_count, MAX_DIRECTORIES));
		return 1;
	}

	// The tables to look into: the root's and every valid directory's.
	std::vector<std::pair<std::string, std::uint16_t>> tables{{"", SECTOR_ROOT}};
	std::set<std::string> directory_names;
	for (const DirEntry &directory : fs.read_vdir().directories) {
		if (directory.name.empty()) {
			checker.error("a directory without a name");
		}
		if (!directory_names.insert(directory.name).second) {
			checker.error(std::format("directory {} is there twice", directory.name));
		}
		if (directory.table_sector <= SECTOR_ROOT || !image.contains(directory.table_sector, 1)) {
			checker.error(std::format("directory {}: file table sector {} is invalid", directory.name,
				directory.table_sector));
			continue;
		}
		checker.claim(directory.table_sector, 1, std::format("the table of {}", directory.name), false);
		tables.emplace_back(directory.name, directory.table_sector);
	}

	std::size_t files = 0;
	for (const auto &[directory, sector] : tables) {
		const std::uint8_t count = table_count(image.sector(sector));
		if (count > MAX_FILES) {
			checker.error(std::format("{}: {} files, at most {}", directory_text(directory), count, MAX_FILES));
			continue;
		}
		std::set<std::string> names;
		for (const FileEntry &file : fs.read_table(sector).files) {
			++files;
			const std::string path = directory.empty() ? file.name : directory + "/" + file.name;
			if (!names.insert(file.name).second) {
				checker.error(std::format("{} is there twice", path));
			}
			checker.check_file(file, path);
		}
	}

	if (checker.errors() != 0) {
		std::println("{} problems", checker.errors());
		return 1;
	}
	std::println("ok: {} files in {} directories plus the root", files, tables.size() - 1);
	return 0;
}

} // namespace qosfs
