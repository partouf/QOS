// The block devices of the module fs (block_devices.h)
#include "block_devices.h"

#include "qos/memory.h"
#include "qos/modules/ata.h"
#include "qos/storage/fs.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace fs::block_devices {

void AtaBlocks::attach(const ata::Disk disk, const std::uint32_t sectors)
{
	disk_ = disk;
	sectors_ = sectors;
}

std::uint32_t AtaBlocks::block_size() const
{
	return qos::storage::fs::SECTOR_SIZE;
}

std::uint32_t AtaBlocks::block_count() const
{
	return sectors_;
}

bool AtaBlocks::read(const std::uint32_t lba, const std::uint32_t count, void *buffer)
{
	return ata::read(disk_, lba, count,
		std::span<std::byte>{static_cast<std::byte *>(buffer), count * qos::storage::fs::SECTOR_SIZE});
}

bool AtaBlocks::write(const std::uint32_t lba, const std::uint32_t count, const void *buffer)
{
	return ata::write(disk_, lba, count,
		std::span<const std::byte>{static_cast<const std::byte *>(buffer), count * qos::storage::fs::SECTOR_SIZE});
}

void RamBlocks::attach(std::uint8_t *image, const std::uint32_t sectors)
{
	image_ = image;
	sectors_ = sectors;
}

std::uint32_t RamBlocks::block_size() const
{
	return qos::storage::fs::SECTOR_SIZE;
}

std::uint32_t RamBlocks::block_count() const
{
	return sectors_;
}

bool RamBlocks::read(const std::uint32_t lba, const std::uint32_t count, void *buffer)
{
	if (lba > sectors_ || count > sectors_ - lba) {
		return false;
	}
	memcpy(buffer, image_ + lba * qos::storage::fs::SECTOR_SIZE, count * qos::storage::fs::SECTOR_SIZE);
	return true;
}

bool RamBlocks::write(const std::uint32_t lba, const std::uint32_t count, const void *buffer)
{
	if (lba > sectors_ || count > sectors_ - lba) {
		return false;
	}
	memcpy(image_ + lba * qos::storage::fs::SECTOR_SIZE, buffer, count * qos::storage::fs::SECTOR_SIZE);
	return true;
}

} // namespace fs::block_devices
