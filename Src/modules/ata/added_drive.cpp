// A disk another module drives (added_drive.h)
#include "added_drive.h"

namespace qos::storage {

std::uint64_t AddedDrive::sectors() const
{
	return disk_.sectors;
}

std::string_view AddedDrive::model() const
{
	return {disk_.model, disk_.model_length};
}

std::uint32_t AddedDrive::block_sectors() const
{
	return disk_.block_sectors;
}

bool AddedDrive::is_writable() const
{
	return disk_.write != nullptr && disk_.flush != nullptr;
}

bool AddedDrive::read(const std::uint64_t lba, const std::uint32_t count, void *buffer)
{
	return lba < disk_.sectors && count <= disk_.sectors - lba && disk_.read(disk_.context, lba, count, buffer);
}

bool AddedDrive::write(const std::uint64_t lba, const std::uint32_t count, const void *buffer)
{
	return is_writable() && lba < disk_.sectors && count <= disk_.sectors - lba
		&& disk_.write(disk_.context, lba, count, buffer);
}

bool AddedDrive::flush()
{
	return is_writable() && disk_.flush(disk_.context);
}

std::uint32_t AddedDrive::report(const ata::Report kind, const std::span<std::uint8_t, ata::REPORT_SIZE> out)
{
	return disk_.report != nullptr ? disk_.report(disk_.context, kind, out) : 0;
}

SpinLock &AddedDrive::command_lock()
{
	return lock_;
}

} // namespace qos::storage
