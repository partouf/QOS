// Host test of SATA disks with sectors of more than 512 bytes
// (Src/modules/ata/logical_sectors.h; tools/tests/run.sh): reads and writes
// on a disk in memory, compared with a plain copy of what it should hold.
#include "logical_sectors.h"

#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

namespace {

namespace logical_sectors = qos::storage::logical_sectors;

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

constexpr std::uint32_t SECTORS = 1024;

class Disk final : public logical_sectors::Commands {
public:
	Disk(const std::uint32_t block_bytes, const std::uint32_t buffer_bytes)
		: block_bytes_{block_bytes}, bytes(SECTORS * logical_sectors::SECTOR), buffer_(buffer_bytes) {}

	std::span<std::uint8_t> buffer() override { return buffer_; }
	bool read_blocks(const std::uint64_t block, const std::uint32_t blocks) override
	{
		++reads;
		if (!fits(block, blocks) || is_failing_reads) {
			return false;
		}
		std::memcpy(buffer_.data(), bytes.data() + block * block_bytes_, blocks * block_bytes_);
		return true;
	}
	bool write_blocks(const std::uint64_t block, const std::uint32_t blocks) override
	{
		++writes;
		if (!fits(block, blocks)) {
			return false;
		}
		std::memcpy(bytes.data() + block * block_bytes_, buffer_.data(), blocks * block_bytes_);
		return true;
	}

private:
	bool fits(const std::uint64_t block, const std::uint32_t blocks) const
	{
		return blocks != 0 && blocks * block_bytes_ <= buffer_.size() && (block + blocks) * block_bytes_ <= bytes.size();
	}
	std::uint32_t block_bytes_;

public:
	std::vector<std::uint8_t> bytes;
	int reads = 0;
	int writes = 0;
	bool is_failing_reads = false;

private:
	std::vector<std::uint8_t> buffer_;
};

void sizes()
{
	check(logical_sectors::size_in(0, 0, 0) == 512, "no word 106");
	check(logical_sectors::size_in(0x6003, 0, 0) == 512, "512 bytes, 4096 inside");
	check(logical_sectors::size_in(0x5000, 2048, 0) == 4096, "4096 bytes");
	check(logical_sectors::size_in(0xFFFF, 0xFFFF, 0xFFFF) == 512, "word 106 not valid");
	check(logical_sectors::size_in(0x5000, 0, 1) == 131072, "word 118");
	check(logical_sectors::is_usable(512, 65536) && logical_sectors::is_usable(4096, 65536), "512 and 4096 usable");
	check(!logical_sectors::is_usable(520, 65536) && !logical_sectors::is_usable(0, 65536)
		&& !logical_sectors::is_usable(256, 65536) && !logical_sectors::is_usable(131072, 65536), "others not");
}

void random_requests(const std::uint32_t block_sectors, const std::uint32_t buffer_bytes)
{
	const auto name = std::to_string(block_sectors) + " sectors a block, buffer " + std::to_string(buffer_bytes) + ": ";
	Disk disk{block_sectors * logical_sectors::SECTOR, buffer_bytes};
	std::mt19937 random{block_sectors};
	auto expected = disk.bytes;
	bool are_done = true;
	bool are_right = true;
	for (int i = 0; i < 2000; ++i) {
		const auto lba = static_cast<std::uint32_t>(random() % SECTORS);
		const auto count = static_cast<std::uint32_t>(random() % (SECTORS - lba) + 1);
		std::vector<std::uint8_t> data(count * logical_sectors::SECTOR);
		if (i % 2 == 0) {
			for (auto &byte : data) {
				byte = static_cast<std::uint8_t>(random());
			}
			are_done = logical_sectors::write(disk, block_sectors, lba, count, data.data()) && are_done;
			std::memcpy(expected.data() + lba * logical_sectors::SECTOR, data.data(), data.size());
			are_right = are_right && expected == disk.bytes;
		} else {
			are_done = logical_sectors::read(disk, block_sectors, lba, count, data.data()) && are_done;
			are_right = are_right && std::memcmp(expected.data() + lba * logical_sectors::SECTOR, data.data(), data.size()) == 0;
		}
	}
	check(are_done, name + "every command within the disk and the buffer");
	check(are_right, name + "the right bytes");
}

void commands()
{
	std::vector<std::uint8_t> data(256 * logical_sectors::SECTOR);
	Disk disk{4096, 65536};
	check(logical_sectors::write(disk, 8, 8, 256, data.data()) && disk.reads == 0 && disk.writes == 2, "whole blocks: nothing read");
	check(logical_sectors::write(disk, 8, 3, 1, data.data()) && disk.reads == 1 && disk.writes == 3, "a part: its block read first");
	disk.is_failing_reads = true;
	check(!logical_sectors::write(disk, 8, 3, 1, data.data()) && disk.writes == 3, "its block unreadable: not written");
	Disk plain{512, 65536};
	check(logical_sectors::write(plain, 1, 3, 200, data.data()) && plain.reads == 0 && plain.writes == 2, "512 bytes: as before");
}

} // namespace

int main()
{
	sizes();
	commands();
	random_requests(1, 65536);
	random_requests(8, 65536);
	random_requests(8, 4096);
	random_requests(2, 8192);
	std::printf("logical_sectors: %d checks, %d failed\n", checks, failed);
	return failed == 0 ? 0 : 1;
}
