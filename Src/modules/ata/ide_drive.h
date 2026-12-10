#pragma once
// An IDE disk (qos::storage::AtaDisk, legacy ports, PIO) as a Drive. The
// two disks of a channel share its registers, so they share its lock.

#include "drive.h"
#include "qos/storage/ata_disk.h"

namespace qos::storage {

class IdeDrive final : public Drive {
public:
	// Constant-initialised as a global: only the addresses of other globals
	constexpr IdeDrive(AtaDisk &disk, SpinLock &channel_lock) : disk_{disk}, channel_lock_{channel_lock} {}

	// Whether there is an ATA disk this driver can use (IDENTIFY)
	bool probe();

	std::uint64_t sectors() const override;
	std::string_view model() const override;
	bool read(std::uint64_t lba, std::uint32_t count, void *buffer) override;
	bool write(std::uint64_t lba, std::uint32_t count, const void *buffer) override;
	bool flush() override;
	std::uint32_t report(ata::Report kind, std::span<std::uint8_t, ata::REPORT_SIZE> out) override;	// not yet: 0
	SpinLock &command_lock() override;

private:
	AtaDisk &disk_;
	SpinLock &channel_lock_;
};

} // namespace qos::storage
