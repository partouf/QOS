#pragma once

// An ATA (IDE) hard disk, read through the legacy I/O ports in PIO mode
// with polling: no interrupts, no DMA, no timer needed. Compiled into the
// ring 0 module ata (Src/modules/ata/), which offers it to other modules
// (qos/modules/ata.h).
//
//   qos::storage::AtaDisk disk{qos::storage::AtaDisk::PRIMARY, false};	// primary master
//   if (disk.probe() == qos::storage::AtaDisk::Kind::ATA) {
//       disk.read(lba, count, buffer);
//   }
//
// Two channels (primary: ports 0x1F0-0x1F7 + 0x3F6, secondary: 0x170-0x177
// + 0x376), each with a master and a slave: four disks. The two disks of a
// channel share its registers, so one command at a time per channel.
//
// Addressing is LBA28: a 28-bit sector number (up to 128GB), sectors of
// 512 bytes, at most 256 per command. write() ends with FLUSH CACHE, so
// the data is on the medium when it returns true; write_sectors() leaves
// that to a later flush(), so several writes share one. probe() sends
// IDENTIFY: a disk answers with its size and model; a CD-ROM (ATAPI) or a
// SATA device in native mode refuses with a signature in the LBA
// registers, and an empty channel reads 0xFF ("floating bus"). Every wait
// has a limit, so a missing or hung device gives false rather than a hang.
// The device's interrupt (IRQ 14 / 15) is switched off (nIEN).

#include "qos/qos.h"
#include "qos/storage/block_device.h"

#include <cstdint>
#include <string_view>

namespace qos::storage {

class AtaDisk final : public BlockDevice {
public:
	struct Channel {
		std::uint16_t base;	// command registers: base .. base + 7
		std::uint16_t control;	// device control / alternate status
	};
	static constexpr Channel PRIMARY{0x1F0, 0x3F6};
	static constexpr Channel SECONDARY{0x170, 0x376};

	enum class Kind : std::uint8_t {
		NONE,		// nothing there (or it didn't answer)
		ATA,		// a disk this driver can read
		ATAPI,		// a packet device (CD-ROM): needs another driver
		SATA,		// a SATA device in native mode: needs another driver
		UNSUPPORTED,	// a disk without LBA
	};

	constexpr AtaDisk(const Channel channel, const bool slave) : channel_{channel}, slave_{slave} {}

	// Ask the device what it is (IDENTIFY); for an ATA disk, also its size
	// and model
	Kind probe();

	std::uint32_t block_size() const override { return 512; }
	std::uint32_t block_count() const override { return sectors_; }
	bool read(std::uint32_t lba, std::uint32_t count, void *buffer) override;
	bool write(std::uint32_t lba, std::uint32_t count, const void *buffer) override;

	// Like write(), without the FLUSH CACHE: the data may still be in the
	// disk's own cache until flush()
	bool write_sectors(std::uint32_t lba, std::uint32_t count, const void *buffer);
	// FLUSH CACHE: everything written so far is on the medium
	bool flush();

	// The model name from IDENTIFY, without trailing spaces
	std::string_view model() const { return {model_, model_length_}; }

	const Channel &channel() const { return channel_; }

private:
	Channel channel_;
	bool slave_;
	std::uint32_t sectors_ = 0;
	char model_[40] = {};
	std::uint32_t model_length_ = 0;
};

} // namespace qos::storage
