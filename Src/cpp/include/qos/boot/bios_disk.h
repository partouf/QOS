#pragma once

// BlockDevice through BIOS INT 13h, for the boot disk: by LBA through the
// extensions (AH=42h) when the BIOS has them for the drive, otherwise the
// classic CHS way (AH=02h), which reaches only as far as the geometry the
// BIOS reports (on a small IDE disk often just one cylinder: 1008 sectors).
//
//   qos::bios::Disk disk{boot_drive};
//   if (disk.probe()) disk.read(lba, count, buffer);
//
// Reads go through a buffer below 64KB, at most one track at a time (some
// BIOSes can't read across a track), and are retried 3 times with a
// controller reset in between.

#include "qos/storage/block_device.h"

#include <cstdint>

namespace qos::bios {

class Disk final : public storage::BlockDevice {
public:
	constexpr explicit Disk(const std::uint8_t drive) : drive_{drive} {}

	// Ask the BIOS for the geometry (INT 13h AH=08h) and for the
	// extensions and the size by LBA (AH=41h, AH=48h); false if neither way
	// works
	bool probe();

	std::uint32_t block_size() const override { return 512; }
	std::uint32_t block_count() const override;
	bool read(std::uint32_t lba, std::uint32_t count, void *buffer) override;
	// Read-only: stage 2 only loads files
	bool write(std::uint32_t, std::uint32_t, const void *) override { return false; }

	std::uint8_t drive() const { return drive_; }
	std::uint32_t cylinders() const { return cylinders_; }
	std::uint32_t heads() const { return heads_; }
	std::uint32_t sectors_per_track() const { return sectors_per_track_; }
	bool has_lba() const { return has_lba_; }

private:
	bool read_chs(std::uint32_t lba, std::uint8_t count, void *buffer);
	bool read_lba(std::uint32_t lba, std::uint16_t count, void *buffer);
	void reset();

	std::uint8_t drive_;
	std::uint32_t cylinders_ = 0;
	std::uint32_t heads_ = 0;
	std::uint32_t sectors_per_track_ = 0;
	bool has_lba_ = false;
	std::uint32_t lba_blocks_ = 0;	// with has_lba_
};

} // namespace qos::bios
