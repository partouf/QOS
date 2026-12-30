// Changes to an ext4 volume (Src/modules/fs/ext4), for ext4_changes.sh:
//   ext4_changes run IMAGE SEED N [CHECK]   N changes at random, the same made to a model in memory; the
//                                    image compared with the model, now and opened again, and saved over
//                                    IMAGE. What the model has goes to IMAGE.tree, for a comparison with debugfs
//   ext4_changes cut IMAGE SEED N CUTS   as run, but then CUTS times: the disk as a power cut could leave it
//                                    (all writes up to a flush, any of those after it), its journal replayed
//                                    by e2fsck, which must find nothing wrong; every file as it was at the
//                                    commit before or after. The same replayed by fs, also when that is cut off
//   ext4_changes replay IMAGE        a journal debugfs wrote (Linux's kinds) replayed by fs, over IMAGE;
//                                    before that, damaged ones: no crash
//   ext4_changes full IMAGE          files made and written until nothing fits any more, all removed, once more
//   ext4_changes grow IMAGE COUNT    COUNT long names in one directory, each found, every second one removed,
//                                    more made; and two files written in turns, so in many pieces
//   ext4_changes damaged IMAGE SEED N   N times: a few bytes changed, then changes made: whatever comes of
//                                    them, no crash (sanitizers) and no endless loop
//   ext4_changes failing IMAGE       the disk fails somewhere: no more changes, and what was committed is there
#include "ext4_test.h"

#include "ext4/ext4_change.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace ext4_image {

using ext4::Result;

constexpr fs::ext4::Owner OWNER{1000, 70000};
constexpr std::uint32_t NOW = 1798500000;

struct Item {
	bool is_directory = false;
	bool is_executable = false;
	std::string contents;	// a link's target
	bool is_link = false;

	bool operator==(const Item &) const = default;
};
using Model = std::map<std::string, Item>;	// by path; the root isn't in it

std::span<const std::byte> bytes_of(const std::string_view text)
{
	return std::as_bytes(std::span{text});
}

void read_into(ext4::Volume &volume, const std::string &path, const ext4::Node &directory, Model &found)
{
	for (const auto &[name, node] : entries_of(volume, directory)) {
		const auto below = path.empty() ? name : path + "/" + name;
		if (below == "lost+found") {
			continue;
		}
		auto &item = found[below];
		item.is_directory = node.is_directory();
		if (item.is_directory) {
			read_into(volume, below, node, found);
			continue;
		}
		if (node.inode.kind() == ext4::FileKind::LINK) {
			item.is_link = true;
			if (!volume.target(node, item.contents)) {
				item.contents = "unreadable";
			}
			continue;
		}
		item.is_executable = (node.inode.mode & ext4::EXECUTE_BITS) != 0;
		if (node.inode.size() > volume.free_blocks() * volume.layout().block_size + 100000000) {	// damaged
			item.contents = "too large";
			continue;
		}
		item.contents.resize(node.inode.size());
		std::uint32_t done = 0;
		if (!volume.read(node, 0, item.contents, done) || done != item.contents.size()) {
			item.contents = "unreadable";
		}
	}
}

Model model_of(ext4::Volume &volume)
{
	Model found;
	ext4::Node root;
	if (volume.lookup("", root)) {
		read_into(volume, "", root, found);
	}
	return found;
}

std::string difference(const Model &expected, const Model &found)
{
	for (const auto &[path, item] : expected) {
		const auto there = found.find(path);
		if (there == found.end()) {
			return path + " is missing";
		}
		if (!(there->second == item)) {
			return path + " differs (" + std::to_string(there->second.contents.size()) + " bytes, not "
				+ std::to_string(item.contents.size()) + ")";
		}
	}
	for (const auto &[path, item] : found) {
		if (!expected.contains(path)) {
			return path + " shouldn't be there";
		}
	}
	return {};
}

class Player {
public:
	Player(ext4::Volume &volume, const unsigned seed, const bool is_append_only)
		: volume_{volume}, random_{seed}, is_append_only_{is_append_only}
	{
		model = model_of(volume);
	}

	void step()
	{
		++time_;
		switch (random_() % 17) {
		case 0:
		case 1:
		case 2:
		case 3: make(false); break;
		case 4: make(true); break;
		case 5:
		case 6:
		case 7:
		case 8: write(); break;
		case 9: truncate(); break;
		case 10:
		case 11: remove(); break;
		case 12:
		case 13:
		case 14: rename(); break;
		case 15: set_executable(); break;
		case 16: make_link(); break;
		}
	}

	std::uint32_t now() const { return time_; }

	Model model;
	bool is_damaged = false;	// any result is fine
	int refused = 0;
	int full = 0;

private:
	std::string some_name()
	{
		static constexpr std::size_t LENGTHS[] = {1, 3, 8, 12, 20, 60, 255};
		const auto length = LENGTHS[random_() % std::size(LENGTHS)];
		std::string name;
		while (name.size() < length) {
			name += static_cast<char>(random_() % 8 == 0 ? 0x80 + random_() % 0x40 : 'a' + random_() % 26);
		}
		return name;
	}

	std::string some_directory()
	{
		std::vector<std::string> directories{"", "", ""};	// most in the root: it grows large
		for (const auto &[path, item] : model) {
			if (item.is_directory) {
				directories.push_back(path);
			}
		}
		return directories[random_() % directories.size()];
	}

	std::string some_path()
	{
		const auto directory = some_directory();
		return directory.empty() ? some_name() : directory + "/" + some_name();
	}

	// "" if there is none
	std::string some_item(const bool is_file)
	{
		std::vector<std::string> items;
		for (const auto &[path, item] : model) {
			if (!is_file || (!item.is_directory && !item.is_link)) {
				items.push_back(path);
			}
		}
		return items.empty() ? std::string{} : items[random_() % items.size()];
	}

	bool has_something_in(const std::string &path) const
	{
		const auto next = model.upper_bound(path + "/");
		return next != model.end() && next->first.starts_with(path + "/");
	}

	// Whether it was done, which must be as the model says
	template <typename Operation>
	bool apply(const std::string &what, const bool should_be_done, Operation operation)
	{
		const auto result = ext4::apply(volume_, time_, operation);
		if (is_damaged) {
			return result == Result::DONE;
		}
		if (result == Result::NO_SPACE) {
			++full;
			return false;
		}
		refused += result == Result::DONE ? 0 : 1;
		check((result == Result::DONE) == should_be_done && result != Result::FAILED,
			what + ": result " + std::to_string(static_cast<int>(result)));
		return result == Result::DONE;
	}

	void check_ownership(const std::string &path, const std::uint32_t permissions, const ext4::Owner owner)
	{
		ext4::Node node;
		check(volume_.lookup(path, node) && (node.inode.mode & ext4::PERMISSION_BITS) == permissions
			&& node.inode.user() == owner.user && node.inode.group() == owner.group, "ownership of " + path);
	}

	void make(const bool is_directory)
	{
		const auto path = some_path();
		const auto kind = is_directory ? ext4::FileKind::DIRECTORY : ext4::FileKind::REGULAR;
		if (apply("make " + path, !model.contains(path), [&](ext4::Change &change) { return change.make(path, kind, OWNER); })) {
			model[path].is_directory = is_directory;
			check_ownership(path, is_directory ? 0755 : 0644, OWNER);
			const ext4::Owner other{0, 0xFFFFFFFE};
			const std::uint32_t mode = is_directory ? 01750 : 01640;
			if (apply("ownership " + path, true, [&](ext4::Change &change) { return change.set_ownership(path, mode, other); })) {
				check_ownership(path, mode, other);
			}
		}
	}

	void make_link()
	{
		static constexpr std::size_t LENGTHS[] = {1, 20, 59, 60, 61, 300, 1023, 1024, 4095};
		const auto path = some_path();
		const std::string target(LENGTHS[random_() % std::size(LENGTHS)], static_cast<char>('a' + random_() % 26));
		const bool should_be_done = !model.contains(path) && target.size() < volume_.layout().block_size;
		if (apply("link " + path, should_be_done, [&](ext4::Change &change) { return change.make_link(path, target, OWNER); })) {
			model[path] = Item{.is_directory = false, .is_executable = false, .contents = target, .is_link = true};
			check_ownership(path, 0777, OWNER);
			std::size_t end = 0;
			std::string found;
			check(volume_.link_on(path + "/below", nullptr, false, end, found) && end == path.size() && found == target, "through " + path);
			check(!volume_.link_on(path, nullptr, false, end, found) && volume_.link_on(path, nullptr, true, end, found), "at the end, " + path);
		}
	}

	void write()
	{
		const auto path = some_item(true);
		if (path.empty()) {
			return;
		}
		auto &contents = model[path].contents;
		static constexpr std::size_t SIZES[] = {1, 100, 512, 1024, 4096, 5000, 40000, 300000};
		std::string data(random_() % SIZES[random_() % std::size(SIZES)] + 1, '\0');
		const auto first = static_cast<char>(random_());
		for (std::size_t i = 0; i < data.size(); ++i) {
			data[i] = static_cast<char>(first + i * 7 + i / 251);
		}
		const auto offset = is_append_only_ || random_() % 2 == 0 ? contents.size() : random_() % (contents.size() + 1);
		std::uint32_t done = 0;
		if (apply("write " + path, true, [&](ext4::Change &change) { return change.write(path, offset, bytes_of(data), done); })) {
			check(is_damaged || done == data.size() || (done < data.size() && volume_.free_blocks() < 100), "write " + path + ": all of it");
			if (offset + done > contents.size()) {
				contents.resize(offset + done);
			}
			std::copy_n(data.begin(), done, contents.begin() + static_cast<std::ptrdiff_t>(offset));
		}
	}

	void truncate()
	{
		const auto path = some_item(true);
		if (path.empty()) {
			return;
		}
		auto &contents = model[path].contents;
		const auto size = is_append_only_ || random_() % 2 == 0 ? 0 : random_() % (contents.size() + 1);
		if (apply("truncate " + path, true, [&](ext4::Change &change) { return change.truncate(path, size); })) {
			contents.resize(size);
		}
	}

	void remove()
	{
		const auto path = some_item(random_() % 2 == 0);
		if (path.empty()) {
			return;
		}
		if (apply("remove " + path, !has_something_in(path), [&](ext4::Change &change) { return change.remove(path); })) {
			model.erase(path);
		}
	}

	void rename()
	{
		const auto from = some_item(false);
		const auto to = random_() % 3 == 0 ? some_item(false) : some_path();
		if (from.empty()) {
			return;
		}
		const auto item = model[from];
		const auto there = model.find(to);
		const bool should_be_done = from == to
			|| (!(item.is_directory && to.starts_with(from + "/"))
				&& (there == model.end() || (there->second.is_directory == item.is_directory && !has_something_in(to))));
		if (!apply("rename " + from + " to " + to, should_be_done, [&](ext4::Change &change) { return change.rename(from, to); })
			|| from == to) {
			return;
		}
		Model moved{{to, item}};
		for (const auto &[path, below] : model) {
			if (path.starts_with(from + "/")) {
				moved[to + path.substr(from.size())] = below;
			}
		}
		std::erase_if(model, [&](const auto &entry) { return entry.first == from || entry.first.starts_with(from + "/"); });
		for (const auto &[path, below] : moved) {
			model[path] = below;
		}
	}

	void set_executable()
	{
		const auto path = some_item(true);
		if (path.empty()) {
			return;
		}
		const bool wanted = random_() % 2 == 0;
		if (apply("set " + path, true, [&](ext4::Change &change) { return change.set_executable(path, wanted); })) {
			model[path].is_executable = wanted;
		}
	}

	ext4::Volume &volume_;
	std::mt19937 random_;
	bool is_append_only_;
	std::uint32_t time_ = NOW;
};

void check_same(const Model &expected, ext4::Volume &volume, const std::string &what)
{
	const auto wrong = difference(expected, model_of(volume));
	check(wrong.empty(), what + ": " + wrong);
}

// Zeros after every file's end, in its last block: Linux counts on them
void check_ends(ext4::Volume &volume, const Image &image, const Model &model)
{
	const auto size = volume.layout().block_size;
	bool all = true;
	for (const auto &[path, item] : model) {
		const auto in_block = item.contents.size() % size;
		ext4::Node node;
		ext4::Run run;
		if (in_block == 0 || !volume.lookup(path, node)
			|| !volume.run_at(node, static_cast<std::uint32_t>(item.contents.size() / size), run) || run.is_zeros) {
			continue;
		}
		const auto end = image.bytes.begin() + static_cast<std::ptrdiff_t>((run.start + 1) * size);
		all = all && std::all_of(end - static_cast<std::ptrdiff_t>(size - in_block), end, [](const char byte) { return byte == 0; });
	}
	check(all, "zeros after the files' ends");
}

// Where the journal's superblock is; 0 if there is none
std::size_t find_journal(const std::vector<char> &bytes)
{
	for (std::size_t at = 0; at < bytes.size(); at += 1024) {
		if (std::memcmp(bytes.data() + at, "\xC0\x3B\x39\x98\0\0\0\x04", 8) == 0) {
			return at;
		}
	}
	return 0;
}

bool run_quietly(const std::string &command)
{
	return std::system((command + " > /dev/null 2>&1").c_str()) == 0;
}

void open_to_change(ext4::Volume &volume, Image &image)
{
	const auto refusal = open(volume, image);
	if (!check(refusal == ext4::Refusal::NONE && volume.read_only_reason().empty(),
		"opened, to be changed: " + std::string{volume.read_only_reason()})) {
		std::exit(1);
	}
}

void run(const std::string &path, const unsigned seed, const int steps)
{
	Image image{load(path)};
	Model model;
	{
		ext4::Volume volume;
		open_to_change(volume, image);
		Player player{volume, seed, false};
		for (int i = 0; i < steps && failed == 0; ++i) {
			player.step();
			if (i % 97 == 96) {
				check(volume.commit(player.now()), "commit");
			}
			if (i % 400 == 399) {
				check_same(player.model, volume, "after change " + std::to_string(i));
			}
		}
		check(volume.close(player.now()), "close");
		check_same(player.model, volume, "closed");
		model = player.model;
		std::printf("%s: %d changes, %d refused, %d with no room, %zu files and directories left\n", path.c_str(), steps, player.refused,
			player.full, model.size());
	}
	ext4::Volume again;
	check(open(again, image) == ext4::Refusal::NONE, "opened again");
	check_same(model, again, "opened again");
	check_ends(again, image, model);
	save(path, image.bytes);
	const std::filesystem::path tree = path + ".tree";
	for (const auto &[name, item] : model) {
		if (item.is_directory) {
			std::filesystem::create_directories(tree / name);
		} else if (item.is_link) {
			std::filesystem::create_directories((tree / name).parent_path());
			std::filesystem::create_symlink(item.contents, tree / name);
		} else {
			std::filesystem::create_directories((tree / name).parent_path());
			std::ofstream{tree / name, std::ios::binary} << item.contents;
		}
	}
}

// The volume cut off (bytes) opened by fs, itself cut off twice while it
// replays: the files as e2fsck's replay left them, and changes possible again
bool check_own_replay(std::vector<char> bytes, const Model &expected, const std::string &path, std::mt19937 &random, const std::string &what)
{
	for (int cuts = 0; cuts < 2; ++cuts) {
		Image image{bytes};
		image.is_recording = true;
		ext4::Volume volume;
		if (!check(open(volume, image) == ext4::Refusal::NONE, what + ": replayed by fs")) {
			return false;
		}
		const auto end = random() % (image.writes.size() + 1);
		std::size_t flushed = 0;
		for (std::size_t at = 0; at < end; ++at) {
			flushed = image.writes[at].is_flush ? at : flushed;
		}
		for (std::size_t at = 0; at < end; ++at) {
			const auto &write = image.writes[at];
			if (!write.is_flush && (at < flushed || random() % 2 == 0)) {
				std::copy(write.data.begin(), write.data.end(), bytes.begin() + static_cast<std::ptrdiff_t>(write.at));
			}
		}
	}
	{
		Image unchanged{bytes};
		ext4::Volume volume;
		check(open(volume, unchanged) == ext4::Refusal::NONE && volume.close(NOW), what + ": replayed by fs and closed");
		constexpr std::size_t INCOMPATIBLE_AT = 1024 + 0x60;
		check((static_cast<unsigned char>(unchanged.bytes[INCOMPATIBLE_AT]) & ext4::incompatible::RECOVER) == 0,
			what + ": still marked as cut off after the replay");
	}
	Image image{std::move(bytes)};
	{
		ext4::Volume volume;
		if (!check(open(volume, image) == ext4::Refusal::NONE && volume.read_only_reason().empty(), what + ": replayed by fs, to be changed")) {
			return false;
		}
		const auto wrong = difference(expected, model_of(volume));
		if (!check(wrong.empty(), what + ": replayed by fs: " + wrong)) {
			return false;
		}
		Player player{volume, static_cast<unsigned>(random()), true};
		for (int i = 0; i < 10; ++i) {
			player.step();
		}
		check(volume.close(player.now()), what + ": closed after the replay");
	}
	save(path, image.bytes);
	return check(run_quietly("e2fsck -fn " + path), what + ": e2fsck finds something wrong after fs's replay");
}

void replay(const std::string &path)
{
	Image image{load(path)};
	{
		Image untouched{image.bytes};
		untouched.is_read_only = true;
		ext4::Volume volume;
		check(open(volume, untouched) == ext4::Refusal::NEEDS_RECOVERY, "not replayed when it may not be written");
	}
	{
		// Damaged journals: whatever comes of them, no crash and no endless
		// loop; and with checksums, all of it or a refusal
		const auto journal = find_journal(image.bytes);
		const auto superblock = [&](const std::size_t at) { return static_cast<unsigned char>(image.bytes[journal + at]); };
		const bool has_checksums = (superblock(0x2B) & 0x18) != 0;
		std::mt19937 random{1};
		int refused = 0;
		Image damaged{image.bytes};
		for (int round = 0; round < 150; ++round) {
			damaged.bytes = image.bytes;
			for (int i = 0; i < 3; ++i) {
				const auto block = random() % 3 == 0 ? random() % 4 : random() % 340;
				const auto at = journal + block * 1024 + random() % (random() % 2 == 0 ? 64 : 1024);
				damaged.bytes[at] = static_cast<char>(random());
			}
			ext4::Volume volume;
			const auto refusal = open(volume, damaged);
			refused += refusal == ext4::Refusal::NONE ? 0 : 1;
		}
		check(!has_checksums || refused > 100, "damage noticed: " + std::to_string(refused) + " of 150 refused");
		std::printf("%s: %d of 150 damaged journals refused\n", path.c_str(), refused);
	}
	ext4::Volume volume;
	check(open(volume, image) == ext4::Refusal::NONE && volume.has_been_replayed(), "replayed");
	save(path, image.bytes);
}

void cut(const std::string &path, const unsigned seed, const int steps, const int cuts)
{
	Image image{load(path)};
	const auto before = image.bytes;
	struct Commit {
		std::size_t writes;	// made when it was done
		Model model;
	};
	std::vector<Commit> commits;
	{
		ext4::Volume volume;
		open_to_change(volume, image);
		Player player{volume, seed, true};
		image.is_recording = true;
		commits.push_back({0, player.model});
		for (int i = 0; i < steps; ++i) {
			player.step();
			if (i % 23 == 22) {
				check(volume.commit(player.now()), "commit");
				commits.push_back({image.writes.size(), player.model});
			}
		}
	}
	std::mt19937 random{seed};
	const auto journal = find_journal(before);
	check(journal != 0, "the journal found");
	int early = 0;
	const auto &writes = image.writes;
	const auto left = path + ".cut";
	for (int i = 0; i < cuts; ++i) {
		const auto end = random() % (commits.back().writes + 1);
		std::size_t flushed = 0;
		for (std::size_t at = 0; at < end; ++at) {
			flushed = writes[at].is_flush ? at : flushed;
		}
		auto bytes = before;
		for (std::size_t at = 0; at < end; ++at) {
			if (!writes[at].is_flush && (at < flushed || random() % 2 == 0)) {
				std::copy(writes[at].data.begin(), writes[at].data.end(), bytes.begin() + static_cast<std::ptrdiff_t>(writes[at].at));
			}
		}
		save(left, bytes);
		const auto cut_off = bytes;
		const auto what = "cut after " + std::to_string(end) + " of " + std::to_string(writes.size()) + " writes";
		constexpr std::size_t START = 0x1C;
		constexpr std::size_t FEATURES = 1024 + 0x60;
		const bool is_empty = std::memcmp(bytes.data() + journal + START, "\0\0\0", 4) == 0;
		check(is_empty || (bytes[FEATURES] & 4) != 0, what + ": something in the journal, but not marked so");
		static_cast<void>(run_quietly("e2fsck -y -E journal_only " + left));
		if (!check(run_quietly("e2fsck -fn " + left), what + ": e2fsck finds something wrong")) {
			return;
		}
		Image replayed{load(left)};
		replayed.is_read_only = true;
		ext4::Volume volume;
		if (!check(open(volume, replayed) == ext4::Refusal::NONE, what + ": opened")) {
			return;
		}
		const auto found = model_of(volume);
		std::size_t done = 0;
		while (done + 1 < commits.size() && commits[done + 1].writes <= end) {
			++done;
		}
		if (!check_own_replay(cut_off, found, left, random, what)) {
			return;
		}
		const auto older = difference(commits[done].model, found);
		const auto newer = done + 1 < commits.size() ? difference(commits[done + 1].model, found) : older;
		early += older.empty() ? 0 : 1;
		if (!check(older.empty() || newer.empty(), what + ": as at commit " + std::to_string(done) + ": " + older + "; as at the next: " + newer)) {
			return;
		}
	}
	std::printf("%s: %d cuts in %zu writes and %zu commits, %d of them with the unfinished commit there\n", path.c_str(), cuts,
		writes.size(), commits.size() - 1, early);
}

void full(const std::string &path)
{
	Image image{load(path)};
	ext4::Volume volume;
	open_to_change(volume, image);
	const auto free_before = volume.free_blocks();
	const std::string data(700000, 'x');
	std::size_t files[2] = {};
	for (auto &count : files) {
		std::uint32_t done = 0;
		for (;; ++count) {
			const auto name = "file " + std::to_string(count);
			if (ext4::apply(volume, NOW, [&](ext4::Change &change) { return change.make(name, ext4::FileKind::REGULAR, OWNER); }) != Result::DONE) {
				break;
			}
			const auto result = ext4::apply(volume, NOW, [&](ext4::Change &change) { return change.write(name, 0, bytes_of(data), done); });
			if (result != Result::DONE || done < data.size()) {
				check(result == Result::DONE || result == Result::NO_SPACE, "the last write");
				++count;
				break;
			}
		}
		check(volume.free_blocks() < 20, "full: " + std::to_string(volume.free_blocks()) + " blocks free");
		for (std::size_t i = 0; i < count; ++i) {
			const auto name = "file " + std::to_string(i);
			check(ext4::apply(volume, NOW, [&](ext4::Change &change) { return change.remove(name); }) == Result::DONE, "remove " + name);
		}
		check(volume.free_blocks() == free_before, "all of it free again");
	}
	check(files[0] == files[1], "as many files the second time");
	check(volume.close(NOW), "close");
	save(path, image.bytes);
	std::printf("%s: full after %zu files\n", path.c_str(), files[0]);
}

void damaged(const std::string &path, const unsigned seed, const int rounds)
{
	Image image{load(path)};
	{
		ext4::Volume volume;
		open_to_change(volume, image);
		Player player{volume, seed, false};
		for (int i = 0; i < 300; ++i) {
			player.step();
		}
		check(volume.close(player.now()), "close");
	}
	const auto original = image.bytes;
	std::vector<std::size_t> used;
	for (std::size_t block = 1; block < original.size() / 1024; ++block) {
		if (std::string_view{original.data() + block * 1024, 1024}.find_first_not_of('\0') != std::string_view::npos) {
			used.push_back(block * 1024);
		}
	}
	std::mt19937 random{seed};
	int opened = 0;
	for (int round = 0; round < rounds; ++round) {
		for (int i = 0; i < 12; ++i) {
			const auto block = random() % 2 == 0 ? used[random() % std::min<std::size_t>(used.size(), 60)] : used[random() % used.size()];
			image.bytes[block + random() % 1024] = random() % 2 == 0 ? static_cast<char>(0xFF) : static_cast<char>(random());
		}
		ext4::Volume volume;
		if (open(volume, image) == ext4::Refusal::NONE && volume.read_only_reason().empty()) {
			++opened;
			Player player{volume, static_cast<unsigned>(random()), false};
			player.is_damaged = true;
			for (int i = 0; i < 150; ++i) {
				player.step();
			}
			static_cast<void>(volume.close(player.now()));
		}
		image.bytes = original;
	}
	std::printf("%s: %d times damaged, %d of them opened and changed\n", path.c_str(), rounds, opened);
}

void grow(const std::string &path, const int names)
{
	Image image{load(path)};
	ext4::Volume volume;
	open_to_change(volume, image);
	const auto name_of = [](const int number) { return "many/" + std::to_string(number) + std::string(200, 'n'); };
	const auto make = [&](const std::string &name, const ext4::FileKind kind) {
		return ext4::apply(volume, NOW, [&](ext4::Change &change) { return change.make(name, kind, OWNER); });
	};
	const auto check_names = [&](const int step, const std::string &when) {
		int found = 0;
		ext4::Node node;
		for (int i = 0; i < names; ++i) {
			found += volume.lookup(name_of(i), node) == (i % step == 0) ? 1 : 0;
		}
		check(found == names, "names " + when);
		ext4::Node directory;
		check(volume.lookup("many", directory) && entries_of(volume, directory).size() == static_cast<std::size_t>((names + step - 1) / step),
			"listed " + when);
	};
	check(make("many", ext4::FileKind::DIRECTORY) == Result::DONE, "make the directory");
	for (int i = 0; i < names; ++i) {
		check(make(name_of(i), ext4::FileKind::REGULAR) == Result::DONE, "make " + std::to_string(i));
	}
	check_names(1, "all of them");
	for (int i = 1; i < names; i += 2) {
		check(ext4::apply(volume, NOW, [&](ext4::Change &change) { return change.remove(name_of(i)); }) == Result::DONE, "remove " + std::to_string(i));
	}
	check_names(2, "half of them");
	for (int i = 1; i < names; i += 2) {
		check(make(name_of(i), ext4::FileKind::REGULAR) == Result::DONE, "make " + std::to_string(i) + " again");
	}
	check_names(1, "all of them again");

	std::string contents[2];
	const auto write = [&](const int file, const std::size_t offset, const std::string &data) {
		std::uint32_t done = 0;
		const auto name = "file" + std::to_string(file);
		check(ext4::apply(volume, NOW, [&](ext4::Change &change) { return change.write(name, offset, bytes_of(data), done); }) == Result::DONE
			&& done == data.size(), "write " + name);
		contents[file].resize(std::max(contents[file].size(), offset + data.size()));
		contents[file].replace(offset, data.size(), data);
	};
	const auto check_files = [&](const std::string &when) {
		const auto found = model_of(volume);
		check(found.at("file0").contents == contents[0] && found.at("file1").contents == contents[1], "files " + when);
	};
	const auto size = volume.layout().block_size;
	check(make("file0", ext4::FileKind::REGULAR) == Result::DONE && make("file1", ext4::FileKind::REGULAR) == Result::DONE, "make files");
	for (int i = 0; i < 3000; ++i) {
		write(i % 2, contents[i % 2].size(), std::string(size, static_cast<char>('a' + i % 26)));
	}
	check_files("in pieces");
	write(0, size * 700 + 5, std::string(size * 3, 'z'));
	const auto cut_to = size * 400 + 7;
	check(ext4::apply(volume, NOW, [&](ext4::Change &change) { return change.truncate("file1", cut_to); }) == Result::DONE, "truncate");
	contents[1].resize(cut_to);
	check_files("cut");
	check(volume.close(NOW), "close");
	save(path, image.bytes);
}

void failing(const std::string &path)
{
	const auto before = load(path);
	for (std::size_t writes = 1; writes < 200; writes += 7) {
		Image image{before};
		ext4::Volume volume;
		open_to_change(volume, image);
		image.writes_left = writes;
		bool has_failed = false;
		for (int i = 0; i < 60; ++i) {
			const auto name = "f" + std::to_string(i);
			std::uint32_t done = 0;
			const auto make = [&](ext4::Change &change) {
				const auto result = change.make(name, ext4::FileKind::REGULAR, OWNER);
				return result == Result::DONE ? change.write(name, 0, bytes_of("some contents"), done) : result;
			};
			const bool is_done = ext4::apply(volume, NOW, make) == Result::DONE;
			const bool is_committed = volume.commit(NOW);
			ext4::Node node;
			check(!is_done || volume.lookup(name, node), "what was made is there");
			has_failed = has_failed || !is_done || !is_committed;
		}
		check(has_failed, "a failure seen");
		save(path + ".cut", image.bytes);
		static_cast<void>(run_quietly("e2fsck -y -E journal_only " + path + ".cut"));
		check(run_quietly("e2fsck -fn " + path + ".cut"), "after a failure at write " + std::to_string(writes) + ": e2fsck");
	}
}

} // namespace ext4_image

int main(const int count, const char *const *arguments)
{
	namespace test = ext4_image;
	const std::string_view command = count > 2 ? arguments[1] : "";
	const auto number = [&](const int index) { return index < count ? std::atoi(arguments[index]) : 0; };
	if (command == "run") {
		test::run(arguments[2], static_cast<unsigned>(number(3)), number(4));
	} else if (command == "cut") {
		test::cut(arguments[2], static_cast<unsigned>(number(3)), number(4), number(5));
	} else if (command == "replay") {
		test::replay(arguments[2]);
	} else if (command == "full") {
		test::full(arguments[2]);
	} else if (command == "damaged") {
		test::damaged(arguments[2], static_cast<unsigned>(number(3)), number(4));
	} else if (command == "grow") {
		test::grow(arguments[2], number(3));
	} else if (command == "failing") {
		test::failing(arguments[2]);
	} else {
		return 2;
	}
	std::printf("%s: %d checks, %d failed\n", arguments[2], test::checks, test::failed);
	return test::failed == 0 ? 0 : 1;
}
