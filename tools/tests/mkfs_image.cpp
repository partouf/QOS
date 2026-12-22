// mkfs_image IMAGE FIRST_SECTOR SECTORS [LABEL]: sbin/mkfs's FAT32 volume
// (Src/user/mkfs/fat32_format.h) written into a disk image, the same
// sectors in the same order, for tools/tests/fat32_format.sh (fsck.fat
// checks it). Exits with 0, 1 if the layout is refused, 2 on errors.
#include "fat32_format.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

int main(const int argc, char **argv)
{
	namespace fat32_format = mkfs::fat32_format;
	if (argc < 4) {
		std::fprintf(stderr, "usage: mkfs_image IMAGE FIRST_SECTOR SECTORS [LABEL]\n");
		return 2;
	}
	const auto first = std::strtoull(argv[2], nullptr, 0);
	const auto sectors = std::strtoull(argv[3], nullptr, 0);
	const auto label = fat32_format::label_of(argc > 4 ? argv[4] : "");
	fat32_format::Refusal refusal{};
	const auto layout = fat32_format::plan(sectors, first, refusal);
	if (!label || !layout) {
		std::fprintf(stderr, "mkfs_image: refused (%d)\n", static_cast<int>(refusal));
		return 1;
	}
	std::FILE *file = std::fopen(argv[1], "r+b");
	if (file == nullptr) {
		return 2;
	}
	const std::vector<std::uint8_t> zeros(fat32_format::SECTOR_SIZE, 0);
	for (const auto &write : fat32_format::writes(*layout, *label, 0x1234ABCD)) {
		for (std::uint64_t i = 0; i < write.sectors; ++i) {
			const auto *bytes = write.bytes.empty() ? zeros.data() : write.bytes.data() + i * fat32_format::SECTOR_SIZE;
			if (std::fseek(file, static_cast<long>((first + write.first_sector + i) * fat32_format::SECTOR_SIZE), SEEK_SET) != 0
				|| std::fwrite(bytes, fat32_format::SECTOR_SIZE, 1, file) != 1) {
				return 2;
			}
		}
	}
	std::printf("mkfs_image: %u clusters of %u sectors, %u reserved, FATs of %u sectors\n", layout->clusters,
		layout->sectors_per_cluster, layout->reserved_sectors, layout->fat_sectors);
	return std::fclose(file) == 0 ? 0 : 2;
}
