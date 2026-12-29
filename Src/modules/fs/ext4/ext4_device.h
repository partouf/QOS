#pragma once
// The partition an ext4 volume is on (ext4_device.cpp has Blocks): sectors
// from its start on. Writes reach the disk in any order between two
// flushes.
#include "ext4/ext4_reader.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace fs::ext4 {

constexpr std::uint32_t SECTOR_SIZE = 512;

class Device {
public:
	// Whole sectors, as many as the span has. Single ones may come from a
	// cache, more go to the disk.
	virtual bool read(std::uint64_t sector, std::span<std::byte> out) = 0;
	virtual bool write(std::uint64_t sector, std::span<const std::byte> data) = 0;
	virtual bool flush() = 0;	// everything written so far is on the medium

protected:
	~Device() = default;
};

// The same in the volume's blocks (what they are is the caller's to check)
class Blocks {
public:
	constexpr Blocks() = default;
	Blocks(Device &device, const std::uint32_t block_size) : device_{&device}, block_size_{block_size} {}

	bool read(std::uint64_t first, std::span<std::byte> out);
	bool write(std::uint64_t first, std::span<const std::byte> data);
	// Bytes of one block, a sector at a time: those the module ata caches
	bool read_part(std::uint64_t block, std::uint32_t offset, std::span<std::byte> out);
	bool write_part(std::uint64_t block, std::uint32_t offset, std::span<const std::byte> data);
	bool flush();

private:
	std::uint64_t sector_of(const std::uint64_t block) const { return block * (block_size_ / SECTOR_SIZE); }

	Device *device_ = nullptr;
	std::uint32_t block_size_ = 0;
};

// Blocks written one by one: those that follow each other on the disk go
// out together
class Gathering {
public:
	Gathering(Blocks &blocks, std::uint32_t block_size);

	bool add(std::uint64_t number, std::span<const std::byte> block);
	bool finish();	// what is still waiting written; needed at the end

private:
	Blocks &blocks_;
	std::uint32_t block_size_;
	Block buffer_;		// nullptr (no memory for it): each block on its own
	std::uint32_t room_;	// blocks
	std::uint64_t first_ = 0;
	std::uint32_t count_ = 0;
};

} // namespace fs::ext4
