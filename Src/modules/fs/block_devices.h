#pragma once
// The block devices fs's QOS file system reads and writes through
// (block_devices.cpp): an ATA disk of the module ata, or the boot disk in
// memory (memdisk). Each is attached once, in init().
#include "qos/modules/ata.h"
#include "qos/storage/block_device.h"

#include <cstdint>

namespace fs::block_devices {

// An ATA disk of the module ata
class AtaBlocks final : public qos::storage::BlockDevice {
public:
	constexpr AtaBlocks() = default;
	constexpr void attach(const ata::Disk disk, const std::uint32_t sectors)
	{
		disk_ = disk;
		sectors_ = sectors;
	}

	std::uint32_t block_size() const override;
	std::uint32_t block_count() const override;
	bool read(std::uint32_t lba, std::uint32_t count, void *buffer) override;
	// Done when every later read sees it; the module ata puts it on the
	// medium within about a second (ata::write)
	bool write(std::uint32_t lba, std::uint32_t count, const void *buffer) override;

private:
	ata::Disk disk_{};
	std::uint32_t sectors_ = 0;
};

// The boot disk in memory
class RamBlocks final : public qos::storage::BlockDevice {
public:
	constexpr RamBlocks() = default;
	constexpr void attach(std::uint8_t *image, const std::uint32_t sectors)
	{
		image_ = image;
		sectors_ = sectors;
	}

	std::uint32_t block_size() const override;
	std::uint32_t block_count() const override;
	bool read(std::uint32_t lba, std::uint32_t count, void *buffer) override;
	bool write(std::uint32_t lba, std::uint32_t count, const void *buffer) override;

private:
	std::uint8_t *image_ = nullptr;
	std::uint32_t sectors_ = 0;
};

} // namespace fs::block_devices
