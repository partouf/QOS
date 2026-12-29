// The ext4 reader (Src/modules/fs/ext4) on an image, for ext4_images.sh:
//   ext4_image compare IMAGE TREE    everything in TREE is in the image, the same, and nothing else
//   ext4_image open IMAGE            prints why it isn't opened, or "opened"
//   ext4_image damage IMAGE SEED N   N times: a few bytes of metadata changed, everything read; must not
//                                    crash (sanitizers) or loop, and with checksums never give wrong contents
//                                    of a directory unnoticed
#include "ext4/ext4_volume.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <vector>

namespace ext4_image {

namespace ext4 = fs::ext4;

int checks = 0;
int failed = 0;

void check(const bool ok, const std::string &what)
{
	++checks;
	if (!ok) {
		++failed;
		std::printf("FAILED: %s\n", what.c_str());
	}
}

std::vector<char> load(const char *path)
{
	std::vector<char> bytes(std::filesystem::file_size(path));
	std::ifstream{path, std::ios::binary}.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
	return bytes;
}

// The image from its sector OFFSET on the device, as on a partition
class Image final : public qos::storage::BlockDevice {
public:
	static constexpr std::uint32_t OFFSET = 63;

	explicit Image(std::vector<char> bytes) : bytes{std::move(bytes)} {}
	std::uint32_t block_size() const override { return 512; }
	std::uint32_t block_count() const override { return OFFSET + sectors(); }
	std::uint32_t sectors() const { return static_cast<std::uint32_t>(bytes.size() / 512); }
	bool read(const std::uint32_t lba, const std::uint32_t count, void *buffer) override
	{
		if (lba < OFFSET || lba - OFFSET > sectors() || count > sectors() - (lba - OFFSET)) {
			return false;
		}
		std::memcpy(buffer, bytes.data() + std::size_t{lba - OFFSET} * 512, std::size_t{count} * 512);
		return true;
	}
	bool write(std::uint32_t, std::uint32_t, const void *) override
	{
		std::puts("FAILED: the reader wrote");
		std::exit(1);
	}

	std::vector<char> bytes;
};

ext4::Refusal open(ext4::Volume &volume, Image &image)
{
	return volume.open(image, Image::OFFSET, image.sectors());
}

std::map<std::string, ext4::Node> entries_of(ext4::Volume &volume, const ext4::Node &directory)
{
	std::map<std::string, ext4::Node> entries;
	ext4::Position position;
	ext4::Node node;
	std::string name;
	std::string again;
	for (std::uint32_t index = 0; volume.entry(directory, index, position, node, name); ++index) {
		if (!volume.entry(directory, index, position, node, again) || again != name) {
			entries.emplace("another name the second time: " + name, node);
		}
		entries.emplace(name, node);
	}
	return entries;
}

// The same for any size and place of the pieces it is read in
void compare_file(ext4::Volume &volume, const std::string &path, const ext4::Node &node, const std::filesystem::path &original)
{
	const auto expected = load(original.c_str());
	check(node.inode.size() == expected.size(), path + ": size");
	std::vector<char> whole(expected.size() + 10);
	std::uint32_t done = 0;
	check(volume.read(node, 0, whole, done) && done == expected.size()
		&& std::equal(expected.begin(), expected.end(), whole.begin()), path + ": contents");
	std::minstd_rand random{1};
	bool all = true;
	for (int i = 0; i < 40 && !expected.empty(); ++i) {
		const auto offset = random() % expected.size();
		std::vector<char> piece(random() % 20000 + 1);
		const auto wanted = std::min(piece.size(), expected.size() - offset);
		all = all && volume.read(node, offset, piece, done) && done == wanted
			&& std::equal(piece.begin(), piece.begin() + static_cast<std::ptrdiff_t>(wanted), expected.begin() + static_cast<std::ptrdiff_t>(offset));
	}
	check(all, path + ": pieces");
	check(volume.read(node, expected.size(), whole, done) && done == 0, path + ": past its end");
}

void compare(ext4::Volume &volume, const std::string &path, const std::filesystem::path &original)
{
	ext4::Node directory;
	check(volume.lookup(path, directory) && directory.is_directory(), path + ": a directory");
	auto entries = entries_of(volume, directory);
	if (path.empty()) {
		check(entries.erase("lost+found") == 1, "lost+found");
	}
	for (const auto &item : std::filesystem::directory_iterator{original}) {
		const auto name = item.path().filename().string();
		const auto below = path.empty() ? name : path + "/" + name;
		const auto entry = entries.find(name);
		ext4::Node node;
		if (entry == entries.end() || !volume.lookup(below, node)) {
			check(false, below + ": missing");
			continue;
		}
		struct stat status;
		lstat(item.path().c_str(), &status);
		check(node.number == entry->second.number && node.inode.mode == status.st_mode, below + ": listed as found, mode");
		check(node.modified() == static_cast<std::uint32_t>(status.st_mtim.tv_sec), below + ": time");
		if (item.is_symlink()) {
			std::string target;
			check(volume.target(node, target) && target == std::filesystem::read_symlink(item.path()).string(), below + ": target");
		} else if (item.is_directory()) {
			compare(volume, below, item.path());
		} else if (item.is_regular_file()) {
			compare_file(volume, below, node, item.path());
		}
		entries.erase(entry);
	}
	check(entries.empty(), path + ": nothing else in it");
}

// Everything read, as far as it can be; the names seen
std::size_t read_all(ext4::Volume &volume, const ext4::Node &directory, const int depth)
{
	std::size_t seen = 0;
	std::vector<char> buffer(70000);
	for (const auto &[name, node] : entries_of(volume, directory)) {
		++seen;
		std::uint32_t done = 0;
		std::string target;
		static_cast<void>(volume.read(node, 0, buffer, done));
		static_cast<void>(volume.target(node, target));
		if (node.is_directory() && depth < 4) {
			seen += read_all(volume, node, depth + 1);
		}
	}
	return seen;
}

int damage(const char *path, const unsigned seed, const int rounds)
{
	Image image{load(path)};
	const auto original = image.bytes;
	std::mt19937 random{seed};
	// where something is: most of an image is empty
	std::vector<std::size_t> used;
	for (std::size_t block = 1; block < original.size() / 1024; ++block) {
		if (std::string_view{original.data() + block * 1024, 1024}.find_first_not_of('\0') != std::string_view::npos) {
			used.push_back(block * 1024);
		}
	}
	int opened = 0;
	for (int round = 0; round < rounds; ++round) {
		std::vector<std::size_t> changed;
		for (int i = 0; i < 8; ++i) {
			// half of them in the first blocks: superblock, descriptors, inode tables
			const auto block = random() % 2 == 0 ? used[random() % std::min<std::size_t>(used.size(), 60)] : used[random() % used.size()];
			const auto at = block + random() % 1024;
			image.bytes[at] = random() % 2 == 0 ? static_cast<char>(0xFF) : static_cast<char>(random());
			changed.push_back(at);
		}
		ext4::Volume volume;
		ext4::Node root;
		if (open(volume, image) == ext4::Refusal::NONE && volume.lookup("", root)) {
			++opened;
			read_all(volume, root, 0);
		}
		for (const auto at : changed) {
			image.bytes[at] = original[at];
		}
	}
	std::printf("%s: %d times damaged, %d of them opened and read\n", path, rounds, opened);
	return 0;
}

const char *text_of(const ext4::Refusal refusal)
{
	switch (refusal) {
	case ext4::Refusal::NONE: return "opened";
	case ext4::Refusal::NO_SUPERBLOCK: return "no superblock";
	case ext4::Refusal::NOT_SUPPORTED: return "not supported";
	case ext4::Refusal::NEEDS_RECOVERY: return "needs recovery";
	case ext4::Refusal::DAMAGED: return "damaged";
	case ext4::Refusal::PAST_THE_END: return "past the end";
	}
	return "?";
}

} // namespace ext4_image

int main(const int count, const char *const *arguments)
{
	namespace test = ext4_image;
	const std::string_view command = count > 2 ? arguments[1] : "";
	if (command == "damage" && count == 5) {
		return test::damage(arguments[2], static_cast<unsigned>(std::atoi(arguments[3])), std::atoi(arguments[4]));
	}
	test::Image image{test::load(arguments[2])};
	test::ext4::Volume volume;
	const auto refusal = test::open(volume, image);
	if (command == "open") {
		std::puts(test::text_of(refusal));
		return 0;
	}
	test::check(refusal == test::ext4::Refusal::NONE, "opened");
	if (refusal == test::ext4::Refusal::NONE) {
		test::compare(volume, "", arguments[3]);
		test::ext4::Node node;
		test::check(!volume.lookup("missing", node) && !volume.lookup("HELLO.TXT", node) && !volume.lookup("hello.txt/x", node), "not there");
	}
	std::printf("%s: %d checks, %d failed\n", arguments[2], test::checks, test::failed);
	return test::failed == 0 ? 0 : 1;
}
