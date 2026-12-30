// An ext4 volume as sbin/mkfs makes it, into a file, for ext4_format.sh:
//   ext4_format_image IMAGE SECTORS LABEL
// The file is full of old contents first, where the volume says nothing
// about them (sampled: 4KB in every 64KB)
#include "ext4_format.h"

#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <unistd.h>
#include <vector>

namespace format = mkfs::ext4_format;

class File final : public format::Output {
public:
	explicit File(const int file) : file_{file} {}
	bool write(const std::uint64_t block, const std::span<const std::byte> blocks) override
	{
		return pwrite(file_, blocks.data(), blocks.size(), static_cast<off_t>(block * format::BLOCK_SIZE)) == static_cast<ssize_t>(blocks.size());
	}
	bool clear(const std::uint64_t block, const std::uint32_t count) override
	{
		return write(block, std::vector<std::byte>(std::size_t{count} * format::BLOCK_SIZE));
	}

private:
	int file_;
};

int main(const int count, const char *const *arguments)
{
	if (count != 4) {
		return 2;
	}
	const auto sectors = std::strtoull(arguments[2], nullptr, 10);
	format::Refusal refusal{};
	const auto layout = format::plan(sectors, refusal);
	if (!layout) {
		std::printf("refused: too %s\n", refusal == format::Refusal::TOO_SMALL ? "small" : "big");
		return 1;
	}
	const int file = open(arguments[1], O_RDWR | O_CREAT | O_TRUNC, 0644);
	if (file < 0 || ftruncate(file, static_cast<off_t>(sectors * format::SECTOR_SIZE)) != 0) {
		return 2;
	}
	const std::vector<std::byte> old(format::BLOCK_SIZE, std::byte{0xA5});
	File output{file};
	for (std::uint64_t block = 0; block < std::min<std::uint64_t>(layout->blocks, 262144); block += 16) {
		output.write(block, old);
	}
	const format::Identity identity{.label = arguments[3], .uuid = {1, 2, 3, 4, 5, 6, 0x47, 8, 0x89, 10, 11, 12, 13, 14, 15, 16},
		.hash_seed = {9, 8, 7, 6, 5, 4, 3, 2, 1}, .now = 1798500000};
	return format::make(*layout, identity, output) && close(file) == 0 ? 0 : 2;
}
