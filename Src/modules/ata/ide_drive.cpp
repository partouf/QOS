// An IDE disk as a Drive (see ide_drive.h)
#include "ide_drive.h"

namespace qos::storage {

bool IdeDrive::probe()
{
	return disk_.probe() == AtaDisk::Kind::ATA;
}

std::uint32_t IdeDrive::sectors() const
{
	return disk_.block_count();
}

std::string_view IdeDrive::model() const
{
	return disk_.model();
}

bool IdeDrive::read(const std::uint32_t lba, const std::uint32_t count, void *buffer)
{
	return disk_.read(lba, count, buffer);
}

bool IdeDrive::write(const std::uint32_t lba, const std::uint32_t count, const void *buffer)
{
	return disk_.write_sectors(lba, count, buffer);
}

bool IdeDrive::flush()
{
	return disk_.flush();
}

SpinLock &IdeDrive::command_lock()
{
	return channel_lock_;
}

} // namespace qos::storage
