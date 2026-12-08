// ATA (IDE) disks in PIO mode with polling (see qos/storage/ata_disk.h)
#include "qos/storage/ata_disk.h"
#include "qos/io.h"

#include <cstdint>

// Internal to this file
namespace qos::storage::ata_disk::detail {

// Command register offsets from Channel::base
constexpr std::uint16_t DATA = 0;
constexpr std::uint16_t SECTOR_COUNT = 2;
constexpr std::uint16_t LBA_LOW = 3;
constexpr std::uint16_t LBA_MID = 4;
constexpr std::uint16_t LBA_HIGH = 5;
constexpr std::uint16_t DRIVE = 6;	// bits 0-3: LBA 24-27, bit 4: slave, bit 6: LBA
constexpr std::uint16_t STATUS = 7;	// read
constexpr std::uint16_t COMMAND = 7;	// write

// Status bits
constexpr std::uint8_t ERR = 1u << 0;
constexpr std::uint8_t DRQ = 1u << 3;	// data ready to transfer
constexpr std::uint8_t DF = 1u << 5;	// device fault
constexpr std::uint8_t BSY = 1u << 7;
constexpr std::uint8_t FLOATING = 0xFF;	// no controller on the channel

// Device control (Channel::control) bits
constexpr std::uint8_t NIEN = 1u << 1;	// no interrupts from the device

// Commands
constexpr std::uint8_t READ_SECTORS = 0x20;
constexpr std::uint8_t WRITE_SECTORS = 0x30;
constexpr std::uint8_t FLUSH_CACHE = 0xE7;
constexpr std::uint8_t IDENTIFY = 0xEC;

constexpr std::uint8_t DRIVE_BASE = 0xA0;	// bits 5 and 7: always set (obsolete)
constexpr std::uint8_t DRIVE_LBA = 0x40;
constexpr std::uint8_t DRIVE_SLAVE = 0x10;

constexpr std::uint32_t WORDS_PER_SECTOR = 256;
constexpr std::uint32_t LBA28_LIMIT = 1u << 28;
constexpr std::uint32_t MAX_PER_COMMAND = 256;	// a count of 0 means 256

// How often a wait polls the status before it gives up (a disk answers
// in microseconds; this is far more than enough, and finite)
constexpr std::uint32_t WAIT_POLLS = 1'000'000;

// About 400ns: the time a device may take before its status is valid
// after a drive select or a command. Each read of the alternate status
// takes about 100ns.
void settle(const AtaDisk::Channel &channel)
{
	for (int i = 0; i < 4; ++i) {
		qos::inb(channel.control);
	}
}

// Wait until BSY is clear; the last status (with BSY set: timed out)
std::uint8_t wait_not_busy(const AtaDisk::Channel &channel)
{
	std::uint8_t status = BSY;
	for (std::uint32_t i = 0; i < WAIT_POLLS && (status & BSY) != 0; ++i) {
		status = qos::inb(channel.base + STATUS);
	}
	return status;
}

// Wait until the device has data (DRQ) or reports an error; true for data
bool wait_for_data(const AtaDisk::Channel &channel)
{
	for (std::uint32_t i = 0; i < WAIT_POLLS; ++i) {
		const auto status = qos::inb(channel.base + STATUS);
		if ((status & BSY) != 0) {
			continue;
		}
		if ((status & (ERR | DF)) != 0) {
			return false;
		}
		if ((status & DRQ) != 0) {
			return true;
		}
	}
	return false;
}

// One sector's 256 words from the data register; buffer need not be aligned
void read_words(const AtaDisk::Channel &channel, std::uint8_t *buffer)
{
	qos::insw(channel.base + DATA, buffer, WORDS_PER_SECTOR);
}

// One sector's 256 words to the data register; buffer need not be aligned
void write_words(const AtaDisk::Channel &channel, const std::uint8_t *buffer)
{
	qos::outsw(channel.base + DATA, buffer, WORDS_PER_SECTOR);
}

// Select the drive and send command for count (1..256) sectors from lba
// (LBA28); false if the device stays busy
bool send_command(const AtaDisk::Channel &channel, const bool slave, const std::uint32_t lba, const std::uint32_t count,
	const std::uint8_t command)
{
	if ((wait_not_busy(channel) & BSY) != 0) {
		return false;
	}
	qos::outb(channel.base + DRIVE, DRIVE_BASE | DRIVE_LBA | (slave ? DRIVE_SLAVE : 0) | ((lba >> 24) & 0x0F));
	settle(channel);
	qos::outb(channel.base + SECTOR_COUNT, static_cast<std::uint8_t>(count));	// 256 -> 0
	qos::outb(channel.base + LBA_LOW, static_cast<std::uint8_t>(lba));
	qos::outb(channel.base + LBA_MID, static_cast<std::uint8_t>(lba >> 8));
	qos::outb(channel.base + LBA_HIGH, static_cast<std::uint8_t>(lba >> 16));
	qos::outb(channel.base + COMMAND, command);
	settle(channel);
	return true;
}

} // namespace qos::storage::ata_disk::detail


namespace qos::storage {

namespace detail = qos::storage::ata_disk::detail;

AtaDisk::Kind AtaDisk::probe()
{
	sectors_ = 0;
	model_length_ = 0;
	if (qos::inb(channel_.base + detail::STATUS) == detail::FLOATING) {
		return Kind::NONE;
	}
	qos::outb(channel_.control, detail::NIEN);
	qos::outb(channel_.base + detail::DRIVE, detail::DRIVE_BASE | (slave_ ? detail::DRIVE_SLAVE : 0));
	detail::settle(channel_);
	qos::outb(channel_.base + detail::SECTOR_COUNT, 0);
	qos::outb(channel_.base + detail::LBA_LOW, 0);
	qos::outb(channel_.base + detail::LBA_MID, 0);
	qos::outb(channel_.base + detail::LBA_HIGH, 0);
	qos::outb(channel_.base + detail::COMMAND, detail::IDENTIFY);
	detail::settle(channel_);
	if (qos::inb(channel_.base + detail::STATUS) == 0) {
		return Kind::NONE;	// no device at this position
	}
	if ((detail::wait_not_busy(channel_) & detail::BSY) != 0) {
		return Kind::NONE;
	}

	// Packet and SATA devices refuse detail::IDENTIFY and say what they are here
	const auto mid = qos::inb(channel_.base + detail::LBA_MID);
	const auto high = qos::inb(channel_.base + detail::LBA_HIGH);
	if (mid == 0x14 && high == 0xEB) {
		return Kind::ATAPI;
	}
	if (mid == 0x3C && high == 0xC3) {
		return Kind::SATA;
	}
	if (mid != 0 || high != 0 || !detail::wait_for_data(channel_)) {
		return Kind::NONE;
	}

	std::uint8_t identify[detail::WORDS_PER_SECTOR * 2];
	detail::read_words(channel_, identify);
	const auto word = [&](const std::uint32_t i) {
		return static_cast<std::uint16_t>(identify[2 * i] | (identify[2 * i + 1] << 8));
	};

	// Words 27-46: the model, two characters per word, high byte first
	for (std::uint32_t i = 0; i < 20; ++i) {
		model_[2 * i] = static_cast<char>(word(27 + i) >> 8);
		model_[2 * i + 1] = static_cast<char>(word(27 + i));
	}
	model_length_ = sizeof(model_);
	while (model_length_ > 0 && (model_[model_length_ - 1] == ' ' || model_[model_length_ - 1] == '\0')) {
		--model_length_;
	}

	constexpr std::uint16_t LBA_SUPPORTED = 1u << 9;	// word 49
	if ((word(49) & LBA_SUPPORTED) == 0) {
		return Kind::UNSUPPORTED;
	}
	sectors_ = word(60) | (static_cast<std::uint32_t>(word(61)) << 16);	// LBA28 sectors
	return Kind::ATA;
}

bool AtaDisk::read(std::uint32_t lba, std::uint32_t count, void *buffer)
{
	if (std::uint64_t{lba} + count > sectors_ || std::uint64_t{lba} + count > detail::LBA28_LIMIT) {
		return false;
	}
	auto *bytes = static_cast<std::uint8_t *>(buffer);
	while (count > 0) {
		const auto chunk = count < detail::MAX_PER_COMMAND ? count : detail::MAX_PER_COMMAND;
		if (!detail::send_command(channel_, slave_, lba, chunk, detail::READ_SECTORS)) {
			return false;
		}
		for (std::uint32_t i = 0; i < chunk; ++i) {
			if (!detail::wait_for_data(channel_)) {
				return false;
			}
			detail::read_words(channel_, bytes);
			bytes += detail::WORDS_PER_SECTOR * 2;
		}
		lba += chunk;
		count -= chunk;
	}
	return true;
}

bool AtaDisk::write(const std::uint32_t lba, const std::uint32_t count, const void *buffer)
{
	return write_sectors(lba, count, buffer) && flush();
}

bool AtaDisk::write_sectors(std::uint32_t lba, std::uint32_t count, const void *buffer)
{
	if (std::uint64_t{lba} + count > sectors_ || std::uint64_t{lba} + count > detail::LBA28_LIMIT) {
		return false;
	}
	const auto *bytes = static_cast<const std::uint8_t *>(buffer);
	while (count > 0) {
		const auto chunk = count < detail::MAX_PER_COMMAND ? count : detail::MAX_PER_COMMAND;
		if (!detail::send_command(channel_, slave_, lba, chunk, detail::WRITE_SECTORS)) {
			return false;
		}
		// per sector: the device asks for the data (detail::DRQ), then reports
		// errors with detail::ERR / detail::DF
		for (std::uint32_t i = 0; i < chunk; ++i) {
			if (!detail::wait_for_data(channel_)) {
				return false;
			}
			detail::write_words(channel_, bytes);
			bytes += detail::WORDS_PER_SECTOR * 2;
		}
		lba += chunk;
		count -= chunk;
	}
	return (detail::wait_not_busy(channel_) & (detail::BSY | detail::ERR | detail::DF)) == 0;
}

bool AtaDisk::flush()
{
	// Until the cache is flushed, "written" may mean "in the disk's cache"
	if ((detail::wait_not_busy(channel_) & detail::BSY) != 0) {
		return false;
	}
	qos::outb(channel_.base + detail::DRIVE, detail::DRIVE_BASE | detail::DRIVE_LBA | (slave_ ? detail::DRIVE_SLAVE : 0));
	detail::settle(channel_);
	qos::outb(channel_.base + detail::COMMAND, detail::FLUSH_CACHE);
	detail::settle(channel_);
	const auto status = detail::wait_not_busy(channel_);
	return (status & (detail::BSY | detail::ERR | detail::DF)) == 0;
}

} // namespace qos::storage
