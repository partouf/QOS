// fatbench: how fast the module fs works on the FAT32 data partition, and
// whether it still works right while doing it (Docs/Fat32.md, "Measuring").
// Its phases are what unpacking an archive or checking out a repository
// does: many files with long names that start alike in one directory, a
// tree of directories, one large file written a piece at a time, a file
// written in pieces of 1MB (as cp and tar write), listing,
// looking up names that aren't there, reading everything back, renaming
// (a directory moved into another and back, checked, not timed) and
// removing. Only the operations are timed: what is checked (every
// file's contents, that a renamed file's old name is gone) is checked
// outside the phases. Each phase prints its
// time and what the module ata's sector cache did meanwhile
// (ata::cache_counters: reads that hit or missed it, reads and writes
// straight to the disk, blocks written back, flushes); tools/fatbench.sh
// runs it on a fresh test disk. Every file's contents are checked; a
// summary line ends it:
//
//   fatbench [SCALE [VOLUME]]   under VOLUME/fatbench (default: data; made
//                       fresh: refused if it is there), any volume, ext4
//                       too; SCALE (1 to 20, default 1) multiplies the
//                       file counts and sizes
//
// Exits with the number of failed checks (or 1 if it couldn't start).
#include "qos/modules/ata.h"
#include "qos/modules/fs.h"
#include "qos/runtime/clock.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <charconv>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fatbench::detail {

constexpr std::string_view VOLUME = "data";	// if none is given
constexpr std::uint32_t PIECE = 4096;	// the large file is written in pieces of this
constexpr std::uint32_t STREAM_PIECE = 1024 * 1024;	// the stream file in pieces of this (as cp, tar)

struct Sizes {
	std::uint32_t alike_files;	// in one directory, long names starting alike
	std::uint32_t alike_size;
	std::uint32_t tree_directories;
	std::uint32_t tree_files;	// in each of them
	std::uint32_t tree_size;
	std::uint32_t large_size;	// one file, written in PIECEs
	std::uint32_t stream_size;	// one file, written in STREAM_PIECEs
	std::uint32_t renamed;		// of the alike files
	std::uint32_t absent;		// names looked up in the alike directory that aren't there
};

Sizes sizes_for(const std::uint32_t scale)
{
	return {.alike_files = 25 * scale, .alike_size = 700, .tree_directories = 2 * scale, .tree_files = 10,
		.tree_size = 2000, .large_size = 256 * 1024 * scale,
		.stream_size = 16 * 1024 * 1024 * scale, .renamed = 5 * scale, .absent = 5 * scale};
}

std::uint32_t checks = 0;
std::uint32_t failed = 0;

void check(const bool is_right, const std::string_view what)
{
	++checks;
	if (!is_right) {
		++failed;
		qos::runtime::println(qos::runtime::stream::err(), "fatbench: FAILED: {}", what);
	}
}

std::uint64_t now_microseconds()
{
	const auto time = qos::runtime::clock::monotonic();
	return time ? static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(*time).count()) : 0;
}

ata::CacheCounters cache_counters_now()
{
	ata::CacheCounters counters{};
	static_cast<void>(ata::cache_counters(counters));
	return counters;
}

// A phase: its time and the sector cache's counts while it ran, printed
// when it ends: two lines, one with the time, one with the counts
//   fatbench: alike          150 files     1234 ms       121 files/s
//             reads 300 (hit 200, missed 100), 10 direct (80 sectors); writes 300 cached, 150 direct (300 sectors), 290 back, 2 flushes
class Phase {
public:
	explicit Phase(std::string_view name, std::uint64_t amount, std::string_view unit)
		: name_{name}, amount_{amount}, unit_{unit}, before_{cache_counters_now()}, started_{now_microseconds()}
	{
	}
	Phase(const Phase &) = delete;
	Phase &operator=(const Phase &) = delete;
	~Phase()
	{
		const auto took = now_microseconds() - started_;
		const auto after = cache_counters_now();
		const auto per_second = took == 0 ? 0 : amount_ * 1000000 / took;
		qos::runtime::println("fatbench: {:<10} {:>8} {:<5} {:>7} ms {:>9} {}/s", name_, amount_, unit_, took / 1000,
			per_second, unit_);
		qos::runtime::println("          reads {} (hit {}, missed {}), {} direct ({} sectors); writes {} cached, "
			"{} direct ({} sectors), {} back, {} flushes ({} full)",
			after.cached_reads - before_.cached_reads, after.hits - before_.hits, after.misses - before_.misses,
			after.direct_reads - before_.direct_reads, after.direct_read_sectors - before_.direct_read_sectors,
			after.cached_writes - before_.cached_writes, after.direct_writes - before_.direct_writes,
			after.direct_write_sectors - before_.direct_write_sectors, after.write_backs - before_.write_backs,
			after.flushes - before_.flushes, after.full_flushes - before_.full_flushes);
	}

private:
	std::string_view name_;
	std::uint64_t amount_;
	std::string_view unit_;
	ata::CacheCounters before_;
	std::uint64_t started_;
};

// The contents a file gets: a pattern from its number, different at every offset
std::string contents_of(const std::uint32_t number, const std::uint32_t size)
{
	std::string data(size, '\0');
	std::uint32_t state = number * 2654435761U + 1;
	for (auto &byte : data) {
		state = state * 1103515245U + 12345U;
		byte = static_cast<char>('a' + (state >> 16) % 26);
	}
	return data;
}

// Long names that start alike, as a repository's test files do
// ("remote-case-0042.commentOnly.directives.labels.json"): each needs an alias
std::string alike_name(const std::uint32_t number)
{
	char digits[8]{};
	const auto written = std::to_chars(digits, digits + sizeof(digits), number + 10000).ptr;
	return "remote-case-" + std::string{digits + 1, written} + ".commentOnly.directives.labels.json";
}

bool write_whole(const std::string_view path, const std::string_view data)
{
	if (!fs::create(path)) {
		return false;
	}
	std::uint32_t done = 0;
	while (done < data.size()) {
		const auto written = fs::write(path, done, data.substr(done));
		if (written == 0 || written == fs::NO_SIZE) {
			return false;
		}
		done += written;
	}
	return true;
}

std::optional<std::string> read_whole(const std::string_view path)
{
	const auto size = fs::size(path);
	if (size == fs::NO_SIZE) {
		return std::nullopt;
	}
	std::string data(size, '\0');
	std::uint32_t done = 0;
	while (done < size) {
		const auto got = fs::read(path, done, std::span<char>{data}.subspan(done));
		if (got == 0 || got == fs::NO_SIZE) {
			return std::nullopt;
		}
		done += got;
	}
	return data;
}

std::uint32_t count_entries(const std::string_view directory)
{
	std::uint32_t count = 0;
	fs::Entry entry{};
	while (fs::entry(directory, count, entry)) {
		++count;
	}
	return count;
}

int run(const Sizes &sizes, const std::string_view volume)
{
	const std::string base = std::string{volume} + "/fatbench";
	const std::string alike_directory = base + "/alike";
	if (fs::exists(base)) {
		qos::runtime::println(qos::runtime::stream::err(), "fatbench: /{} is there already: on a fresh disk only", base);
		return 1;
	}
	if (!fs::make_directory(base) || !fs::make_directory(alike_directory)) {
		qos::runtime::println(qos::runtime::stream::err(), "fatbench: /{} can't be made (no such volume?)", base);
		return 1;
	}
	// Only the operations are timed: what they are given and what is
	// expected back is made before, what they did is checked after
	std::vector<std::string> alike_paths;
	std::vector<std::string> alike_contents;
	for (std::uint32_t number = 0; number < sizes.alike_files; ++number) {
		alike_paths.push_back(alike_directory + "/" + alike_name(number));
		alike_contents.push_back(contents_of(number, sizes.alike_size));
	}
	std::vector<std::string> tree_paths;
	std::vector<std::string> tree_contents;
	for (std::uint32_t directory = 0; directory < sizes.tree_directories; ++directory) {
		for (std::uint32_t file = 0; file < sizes.tree_files; ++file) {
			tree_paths.push_back(base + "/tree" + std::to_string(directory) + "/object" + std::to_string(file)
				+ ".pack");
			tree_contents.push_back(contents_of(100000 + directory * 1000 + file, sizes.tree_size));
		}
	}
	{
		Phase phase{"alike", sizes.alike_files, "files"};
		for (std::uint32_t number = 0; number < sizes.alike_files; ++number) {
			check(write_whole(alike_paths[number], alike_contents[number]), "alike: create " + alike_paths[number]);
		}
	}
	// (not timed) a name that is there is refused: as it is, and on FAT in
	// another case and as the 8.3 alias of the first
	{
		fs::Space space;
		const bool is_fat = fs::space(volume, space) && space.kind != fs::VolumeKind::EXT4;
		const auto first = alike_directory + "/" + alike_name(0);
		std::string upper = first;
		for (auto &c : upper) {
			c = c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
		}
		const auto alias = alike_directory + "/REMOTE~1.JSO";
		check(!fs::create(first), "alike: create again refused");
		check(!is_fat || !fs::create(upper), "alike: create in upper case refused");
		check(!is_fat || (fs::exists(alias) && !fs::create(alias)), "alike: the first's alias is there, create refused");
	}
	{
		Phase phase{"tree", sizes.tree_directories * sizes.tree_files, "files"};
		for (std::uint32_t directory = 0; directory < sizes.tree_directories; ++directory) {
			const auto path = base + "/tree" + std::to_string(directory);
			check(fs::make_directory(path), "tree: make " + path);
			for (std::uint32_t file = 0; file < sizes.tree_files; ++file) {
				const auto index = directory * sizes.tree_files + file;
				check(write_whole(tree_paths[index], tree_contents[index]), "tree: create " + tree_paths[index]);
			}
		}
	}
	const std::string large = base + "/large.bin";
	const auto large_data = contents_of(7, sizes.large_size);
	{
		Phase phase{"large", sizes.large_size / 1024, "KB"};
		check(fs::create(large), "large: create");
		for (std::uint32_t offset = 0; offset < sizes.large_size; offset += PIECE) {
			const auto piece = std::string_view{large_data}.substr(offset, PIECE);
			if (fs::write(large, offset, piece) != piece.size()) {
				check(false, "large: write at " + std::to_string(offset));
				break;
			}
		}
	}
	{
		const std::string stream = base + "/stream.bin";
		const auto stream_data = contents_of(11, sizes.stream_size);
		{
			Phase phase{"stream", sizes.stream_size / 1024, "KB"};
			check(fs::create(stream), "stream: create");
			for (std::uint32_t offset = 0; offset < sizes.stream_size; offset += STREAM_PIECE) {
				const auto piece = std::string_view{stream_data}.substr(offset, STREAM_PIECE);
				if (fs::write(stream, offset, piece) != piece.size()) {
					check(false, "stream: write at " + std::to_string(offset));
					break;
				}
			}
		}
		const auto back = read_whole(stream);
		check(back && *back == stream_data, "stream: read back");
		check(fs::remove(stream), "stream: remove");
	}
	{
		std::uint32_t listed = 0;
		{
			Phase phase{"list", sizes.alike_files, "names"};
			listed = count_entries(alike_directory);
		}
		check(listed == sizes.alike_files, "list: the alike directory's entries");
	}
	{
		// names that aren't there, in the large directory (a file about to
		// be made, a search along a path)
		std::vector<std::string> missing;
		for (std::uint32_t number = 0; number < sizes.absent; ++number) {
			missing.push_back(alike_directory + "/missing-" + alike_name(number));
		}
		std::uint32_t found = 0;
		{
			Phase phase{"absent", sizes.absent, "names"};
			for (const auto &path : missing) {
				found += fs::exists(path) ? 1 : 0;
			}
		}
		check(found == 0, "absent: none found");
	}
	{
		std::vector<std::optional<std::string>> alike_read;
		std::vector<std::optional<std::string>> tree_read;
		{
			Phase phase{"read", sizes.alike_files + sizes.tree_directories * sizes.tree_files, "files"};
			for (const auto &path : alike_paths) {
				alike_read.push_back(read_whole(path));
			}
			for (const auto &path : tree_paths) {
				tree_read.push_back(read_whole(path));
			}
		}
		for (std::uint32_t number = 0; number < sizes.alike_files; ++number) {
			check(alike_read[number] && *alike_read[number] == alike_contents[number], "read: " + alike_paths[number]);
		}
		for (std::uint32_t index = 0; index < tree_paths.size(); ++index) {
			check(tree_read[index] && *tree_read[index] == tree_contents[index], "read: " + tree_paths[index]);
		}
	}
	{
		std::optional<std::string> data;
		{
			Phase phase{"readlarge", sizes.large_size / 1024, "KB"};
			data = read_whole(large);
		}
		check(data && *data == large_data, "read: the large file");
	}
	std::vector<std::string> renamed_paths;
	for (std::uint32_t number = 0; number < sizes.renamed; ++number) {
		renamed_paths.push_back(base + "/tree0/renamed-" + alike_name(number));
	}
	{
		Phase phase{"rename", sizes.renamed, "files"};
		for (std::uint32_t number = 0; number < sizes.renamed; ++number) {
			check(fs::rename(alike_paths[number], renamed_paths[number]), "rename: " + alike_paths[number]);
		}
	}
	for (std::uint32_t number = 0; number < sizes.renamed; ++number) {
		const auto data = read_whole(renamed_paths[number]);
		check(data && *data == alike_contents[number] && !fs::exists(alike_paths[number]),
			"rename: moved " + alike_paths[number]);
	}
	{
		// a directory with what is in it: into another, back again; not into itself
		const std::string from = base + "/tree1";
		const std::string moved = base + "/tree0/moved";
		const auto &inside = tree_paths[sizes.tree_files];	// tree1's first file
		const auto moved_file = moved + inside.substr(from.size());
		check(fs::rename(from, moved) && !fs::exists(from), "rename: a directory into another");
		const auto moved_data = read_whole(moved_file);
		check(moved_data && *moved_data == tree_contents[sizes.tree_files], "rename: its file there");
		check(!fs::rename(base + "/tree0", moved + "/x"), "rename: not a directory into itself");
		check(fs::rename(moved, from) && !fs::exists(moved), "rename: the directory back");
		const auto back = read_whole(inside);
		check(back && *back == tree_contents[sizes.tree_files], "rename: its file back");
	}
	{
		// a directory is removed only when empty: its removal checks that
		// its files went
		Phase phase{"remove", sizes.alike_files + sizes.tree_directories * sizes.tree_files + 1, "files"};
		for (std::uint32_t number = 0; number < sizes.alike_files; ++number) {
			const auto &path = number < sizes.renamed ? renamed_paths[number] : alike_paths[number];
			check(fs::remove(path), "remove: " + path);
		}
		for (std::uint32_t directory = 0; directory < sizes.tree_directories; ++directory) {
			for (std::uint32_t file = 0; file < sizes.tree_files; ++file) {
				const auto &path = tree_paths[directory * sizes.tree_files + file];
				check(fs::remove(path), "remove: " + path);
			}
			const auto path = base + "/tree" + std::to_string(directory);
			check(fs::remove(path), "remove: " + path);
		}
		check(fs::remove(large), "remove: the large file");
		check(fs::remove(alike_directory), "remove: the alike directory");
		check(fs::remove(base), "remove: " + base);
	}
	check(!fs::exists(base), base + " is gone");
	qos::runtime::println("fatbench: {} checks, {} failed", checks, failed);
	return static_cast<int>(failed);
}

} // namespace fatbench::detail

int main()
{
	std::uint32_t scale = 1;
	const auto arguments = qos::runtime::arguments();
	if (arguments.size() > 2) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: fatbench [SCALE [VOLUME]]");
		return 1;
	}
	if (!arguments.empty()) {
		const auto text = arguments[0];
		const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), scale);
		if (error != std::errc{} || end != text.data() + text.size() || scale < 1 || scale > 20) {
			qos::runtime::println(qos::runtime::stream::err(), "fatbench: SCALE is 1 to 20");
			return 1;
		}
	}
	return fatbench::detail::run(fatbench::detail::sizes_for(scale),
		arguments.size() == 2 ? arguments[1] : fatbench::detail::VOLUME);
}
