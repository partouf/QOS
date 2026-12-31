#pragma once
// A disk another module drives (ata::add_disk) as a Drive
#include "drive.h"

namespace qos::storage {

class AddedDrive final : public Drive {
public:
	explicit AddedDrive(const ata::AddedDisk &disk) : disk_{disk} {}

	std::uint64_t sectors() const override;
	std::string_view model() const override;
	std::uint32_t block_sectors() const override;
	bool is_writable() const override;
	bool read(std::uint64_t lba, std::uint32_t count, void *buffer) override;
	bool write(std::uint64_t lba, std::uint32_t count, const void *buffer) override;
	bool flush() override;
	std::uint32_t report(ata::Report kind, std::span<std::uint8_t, ata::REPORT_SIZE> out) override;
	SpinLock &command_lock() override;

private:
	ata::AddedDisk disk_;
	SpinLock lock_;
};

} // namespace qos::storage
