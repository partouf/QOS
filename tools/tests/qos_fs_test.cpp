// The QOS format (Src/cpp/common/qos_fs.cpp) on a disk in memory: directories
// of more files than one file table holds. Leaves its disk as FILE (the
// argument), for tools/qosfs to check
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <format>
#include <map>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "qos/storage/qos_fs.h"	// after the standard ones: it declares strlen and the like itself

namespace {

namespace format = qos::storage::fs;

int checks = 0;
int failures = 0;

void check(const bool passed, const std::string_view what)
{
	++checks;
	if (!passed) {
		++failures;
		std::printf("FAILED: %.*s\n", static_cast<int>(what.size()), what.data());
	}
}

class MemoryDisk final : public qos::storage::BlockDevice {
public:
	explicit MemoryDisk(const std::uint32_t blocks) : bytes(std::size_t{blocks} * format::SECTOR_SIZE) {}

	std::uint32_t block_size() const override { return format::SECTOR_SIZE; }
	std::uint32_t block_count() const override { return static_cast<std::uint32_t>(bytes.size() / format::SECTOR_SIZE); }
	bool read(const std::uint32_t lba, const std::uint32_t count, void *const buffer) override
	{
		if (std::uint64_t{lba} + count > block_count()) {
			return false;
		}
		std::memcpy(buffer, &bytes[std::size_t{lba} * format::SECTOR_SIZE], std::size_t{count} * format::SECTOR_SIZE);
		return true;
	}
	bool write(const std::uint32_t lba, const std::uint32_t count, const void *const buffer) override
	{
		if (std::uint64_t{lba} + count > block_count() || writes_left == 0) {
			return false;
		}
		--writes_left;
		std::memcpy(&bytes[std::size_t{lba} * format::SECTOR_SIZE], buffer, std::size_t{count} * format::SECTOR_SIZE);
		return true;
	}
	format::FileTable &table(const std::uint32_t sector)
	{
		return *reinterpret_cast<format::FileTable *>(&bytes[std::size_t{sector - 1} * format::SECTOR_SIZE]);
	}

	std::vector<std::uint8_t> bytes;
	std::uint32_t writes_left = 0xFFFFFFFF;	// then every write fails: the power is gone
};

using Files = std::map<std::string, std::string>;	// path, contents

std::string contents(qos::storage::QosFs &fs, const std::string &path)
{
	qos::storage::QosFs::File file{};
	if (!fs.open(path, file)) {
		return "(none)";
	}
	std::string text(file.size, '\0');
	std::uint32_t done = 0;
	return fs.read(file, 0, text.data(), file.size, done) && done == file.size ? text : "(unreadable)";
}

std::multiset<std::string> listed(qos::storage::QosFs &fs, const std::string &directory)
{
	std::multiset<std::string> names;
	format::FileEntry entry;
	for (std::uint32_t i = 0; fs.file_entry(directory, i, entry); ++i) {
		names.insert((directory.empty() ? "" : directory + "/") + std::string{entry.name_view()});
	}
	check(names.size() == fs.file_count(directory), "file_count: as many as file_entry gives");
	return names;
}

bool holds(qos::storage::QosFs &fs, const Files &files, const std::vector<std::string> &directories)
{
	std::multiset<std::string> expected;
	for (const auto &[path, text] : files) {
		expected.insert(path);
		if (contents(fs, path) != text) {
			return false;
		}
	}
	std::multiset<std::string> found;
	for (const auto &directory : directories) {
		found.merge(listed(fs, directory));
	}
	return found == expected;
}

bool put(qos::storage::QosFs &fs, const std::string &path, const std::string &text)
{
	std::uint32_t done = 0;
	return fs.create(path, 4) && fs.write(path, 0, text.data(), static_cast<std::uint32_t>(text.size()), done)
		&& done == text.size();
}

void many_files()
{
	MemoryDisk disk{2000};
	qos::storage::QosFs fs{disk};
	Files files;
	check(fs.make_directory("bin") && fs.make_directory("etc"), "two directories");
	std::uint32_t free_before = 0;
	check(fs.free_sectors(free_before) && free_before == 2000 - 5, "free: all but 3 and two tables");
	for (int i = 0; i < 80; ++i) {
		const auto path = std::format("bin/f{}", i);
		files[path] = std::format("{}: {}", path, std::string(static_cast<std::size_t>(i) * 10, 'x'));
		check(put(fs, path, files[path]), "a file");
	}
	check(holds(fs, files, {"", "bin", "etc"}), "80 files in bin, nothing elsewhere");
	std::uint32_t used = 3;
	for (const auto &[path, text] : files) {
		used += static_cast<std::uint32_t>((text.size() + 511) / 512);
	}
	std::uint32_t free = 0;
	check(fs.free_sectors(free) && free == free_before - used, "free: less 3 more tables and the files");
	check(!fs.create("bin/f79", 4) && !fs.create("bin/f0", 4), "a name that is there: refused, in any table");

	check(fs.remove("bin/f3") && fs.remove("bin/f60") && files.erase("bin/f3") + files.erase("bin/f60") == 2, "remove from two tables");
	check(put(fs, "bin/new", "new"), "a new one");
	files["bin/new"] = "new";
	check(disk.table(4).count() == format::MAX_FILES, "it took the free place in the first table");
	check(holds(fs, files, {"", "bin", "etc"}), "the others are there");

	const auto rename = [&](const std::string &from, const std::string &to) {
		check(fs.rename(from, to), "rename " + from + " " + to);
		files[to] = files[from];
		if (from != to) {
			files.erase(from);
		}
		check(holds(fs, files, {"", "bin", "etc"}), "after rename " + from + " " + to);
	};
	rename("bin/f70", "bin/g70");	// in place
	rename("bin/f71", "bin/f1");	// over one of another table
	rename("bin/f2", "bin/f75");	// and the other way round
	rename("bin/f5", "bin/f6");	// over one of the same table
	rename("bin/f7", "bin/f7");	// onto itself
	rename("bin/f8", "etc/f8");	// another directory
	for (int i = 20; i < 50; ++i) {	// until that one needs another table
		rename(std::format("bin/f{}", i), std::format("etc/f{}", i));
	}
	check(disk.table(5).extended == 1, "etc goes on in another table");
	rename("etc/f49", "f49");
	check(fs.set_flags("bin/f79", format::ATTR_EXECUTABLE), "flags in a later table");
	check(fs.truncate("bin/f79", 5), "truncate in a later table");
	files["bin/f79"].resize(5);
	check(holds(fs, files, {"", "bin", "etc"}), "still all there");
}

void removed_directories()
{
	MemoryDisk disk{200};
	qos::storage::QosFs fs{disk};
	check(fs.make_directory("bin") && fs.make_directory("opt") && fs.make_directory("etc"), "three directories");
	check(put(fs, "bin/a", "a") && put(fs, "etc/b", "b") && put(fs, "file", "file"), "files");
	std::uint32_t free_before = 0;
	check(fs.free_sectors(free_before), "free");
	for (int i = 0; i < 60; ++i) {
		check(fs.create(std::format("opt/e{}", i), 4), "files in opt: three tables");
	}
	const auto full = disk.bytes;
	check(!fs.remove_directory("opt") && !fs.remove_directory("none") && !fs.remove_directory("file")
		&& !fs.remove_directory("") && !fs.remove("opt") && disk.bytes == full, "not empty, not there, not a directory: refused");
	for (int i = 0; i < 59; ++i) {
		check(fs.remove(std::format("opt/e{}", i)), "a file away");
	}
	check(disk.table(5).count() == 0 && !fs.remove_directory("opt"), "one file left, in the last table: refused");
	check(fs.remove("opt/e59"), "the last file");
	disk.writes_left = 0;
	check(!fs.remove_directory("opt") && fs.is_directory("opt"), "no power: still there");
	disk.writes_left = 0xFFFFFFFF;
	check(fs.remove_directory("opt") && !fs.is_directory("opt") && !fs.remove_directory("opt"), "gone");
	std::uint32_t free = 0;
	check(fs.free_sectors(free) && free == free_before + 1, "its tables are free");
	format::DirEntry entry;
	check(fs.vdir_entry(1, entry) && entry.name_view() == "etc" && !fs.vdir_entry(2, entry), "the others moved up");
	check(holds(fs, {{"bin/a", "a"}, {"etc/b", "b"}, {"file", "file"}}, {"", "bin", "etc"}), "with their files");
	check(fs.make_directory("opt") && fs.file_count("opt") == 0 && fs.remove_directory("opt"), "made again, empty");
	for (int i = 2; i < 25; ++i) {
		check(fs.make_directory(std::format("d{}", i)), "until the table is full");
	}
	check(!fs.make_directory("more") && fs.remove_directory("d24") && fs.make_directory("more"), "the last one of a full table");
}

// The root's core files stay in its first table, where the boot code looks
void core_files()
{
	MemoryDisk disk{400};
	qos::storage::QosFs fs{disk};
	auto &root = disk.table(format::SECTOR_ROOT);
	root.file_count = 1;
	std::memcpy(root.files[0].name, "QKernel", 7);
	root.files[0].attributes = format::ATTR_CORE;
	root.files[0].sector = 10;
	root.files[0].size = 600;
	for (int i = 0; i < 40; ++i) {
		check(put(fs, std::format("r{}", i), "root"), "a file in the root");
	}
	check(root.extended == 1 && root.files[0].name_view() == "QKernel", "QKernel is still the first");
	const std::string kernel(900, 'k');
	check(fs.replace_core("QKernel", kernel.data(), 900, [] { return true; }) == qos::storage::QosFs::CoreReplacement::REPLACED
		&& contents(fs, "QKernel") == kernel && root.files[0].size == 900, "replace_core");
	check(!fs.rename("r39", "QKernel") && !fs.remove("QKernel"), "a core file isn't replaced or removed");
}

void full_disk()
{
	MemoryDisk disk{6};	// sectors 1-3, bin's table and two more
	qos::storage::QosFs fs{disk};
	check(fs.make_directory("bin"), "bin");
	for (int i = 0; i < 51; ++i) {
		check(fs.create(std::format("bin/e{}", i), 4), "an empty file");
	}
	check(!fs.create("bin/e51", 4) && fs.file_count("bin") == 51, "no sector left: refused");
}

// A list that ends nowhere or goes in a circle: an answer, no endless loop,
// and nothing is written on such a disk
void broken_lists()
{
	for (const std::uint16_t next : {std::uint16_t{0}, std::uint16_t{2}, std::uint16_t{4}, std::uint16_t{5}, std::uint16_t{6},
			 std::uint16_t{999}}) {
		MemoryDisk disk{100};
		qos::storage::QosFs fs{disk};
		check(fs.make_directory("bin"), "bin");
		for (int i = 0; i < 75; ++i) {
			check(fs.create(std::format("bin/e{}", i), 4), "an empty file");
		}
		auto &last = disk.table(disk.table(disk.table(4).next_sector).next_sector);
		check(last.extended == 0 && last.count() == 25, "three tables");
		last.extended = 1;
		last.next_sector = next;
		const auto before = disk.bytes;
		std::uint32_t free = 0;
		qos::storage::QosFs::File file{};
		check(fs.open("bin/e74", file) && !fs.open("bin/none", file), "what is in it is found");
		check(!fs.create("bin/more", 4) && !fs.create("more", 4) && !fs.free_sectors(free), "nothing is added");
		check(disk.bytes == before, "nothing is written");
	}
	// what earlier versions wrote there: zeros, or anything but 1
	MemoryDisk disk{100};
	qos::storage::QosFs fs{disk};
	disk.table(format::SECTOR_ROOT).next_sector = 50;
	check(fs.create("a", 4) && fs.file_count("") == 1, "not extended: next_sector isn't looked at");
}

// Every operation cut off after each of its writes: every other file is
// there, and the one it is about is as before, as after, or (moved) twice
void cut_off()
{
	const auto fill = [](qos::storage::QosFs &fs) {
		Files files;
		check(fs.make_directory("bin") && fs.make_directory("etc"), "directories");
		for (int i = 0; i < 25; ++i) {
			for (const std::string directory : {"bin/f", "etc/f"}) {
				files[directory + std::to_string(i)] = directory;
				check(put(fs, directory + std::to_string(i), directory), "a file");
			}
		}
		return files;
	};
	for (int operation = 0; operation < 2; ++operation) {
		for (std::uint32_t writes = 0; writes <= 3; ++writes) {
			MemoryDisk disk{300};
			qos::storage::QosFs fs{disk};
			auto files = fill(fs);
			disk.writes_left = writes;
			const bool done = operation == 0 ? fs.create("etc/new", 4) : fs.rename("bin/f7", "etc/new");
			check(done == (writes >= (operation == 0 ? 2u : 3u)), "done with all its writes only");
			disk.writes_left = 0xFFFFFFFF;
			const bool is_new = contents(fs, "etc/new") != "(none)";
			const bool is_old = contents(fs, "bin/f7") != "(none)";
			check(is_new == (writes >= 2), "the new one is there once the list points to it");
			check(operation == 0 ? is_old : is_old == !done, "the old one until the new one is");
			files.erase("bin/f7");
			for (const auto &[path, text] : files) {
				check(contents(fs, path) == text, "the others hold");
			}
			check(put(fs, "etc/after", "after") && contents(fs, "etc/after") == "after", "and it goes on");
		}
	}
}

void at_random(const char *const left_as)
{
	std::mt19937 random{20261230};
	MemoryDisk disk{3000};
	qos::storage::QosFs fs{disk};
	Files files;
	const std::vector<std::string> directories{"", "bin", "etc"};
	check(fs.make_directory("bin") && fs.make_directory("etc"), "directories");
	const auto any_path = [&] {
		const auto &directory = directories[random() % 3];
		return (directory.empty() ? "" : directory + "/") + "n" + std::to_string(random() % 90);
	};
	bool agrees = true;
	for (int step = 0; step < 6000 && agrees; ++step) {
		const auto path = any_path();
		const bool is_there = files.contains(path);
		switch (random() % 8) {
		case 0:
			agrees = fs.remove(path) == is_there;
			files.erase(path);
			break;
		case 1: {
			const auto to = any_path();
			agrees = fs.rename(path, to) == is_there;
			if (is_there && path != to) {
				files[to] = files[path];
				files.erase(path);
			}
			break;
		}
		case 2: case 3: {	// more at its end
			const std::string more(random() % 900, static_cast<char>('a' + random() % 26));
			std::uint32_t done = 0;
			const auto size = is_there ? files[path].size() : 0;
			agrees = fs.write(path, static_cast<std::uint32_t>(size), more.data(), static_cast<std::uint32_t>(more.size()), done)
				== is_there;
			if (is_there) {
				agrees = agrees && done == more.size();
				files[path] += more;
			}
			break;
		}
		case 4:
			if (is_there) {
				files[path].resize(files[path].size() / 2);
				agrees = fs.truncate(path, static_cast<std::uint32_t>(files[path].size()));
			}
			break;
		default:
			agrees = fs.create(path, 4) == !is_there;
			files.try_emplace(path);
		}
		if (step % 50 == 0) {
			agrees = agrees && holds(fs, files, directories);
		}
	}
	check(agrees && holds(fs, files, directories), "6000 changes: as the model says");
	if (left_as != nullptr) {
		std::FILE *const out = std::fopen(left_as, "wb");
		check(out != nullptr && std::fwrite(disk.bytes.data(), 1, disk.bytes.size(), out) == disk.bytes.size()
			&& std::fclose(out) == 0, "the disk left behind");
	}
}

} // namespace

int main(const int argc, char **const argv)
{
	many_files();
	removed_directories();
	core_files();
	full_disk();
	broken_lists();
	cut_off();
	at_random(argc > 1 ? argv[1] : nullptr);
	std::printf("qos_fs: %d checks, %d failed\n", checks, failures);
	return failures;
}
