// Changing partition tables and writing volumes (table_changes.h)
#include "table_changes.h"

#include "claims.h"
#include "disks.h"

#include "qos/spinlock.h"
#include "qos/text_line.h"
#include "qos/modules/debug.h"
#include "qos/modules/programs.h"
#include "qos/modules/randomness.h"

namespace ata::table_changes::detail {

namespace partition_editor = qos::storage::partition_editor;
namespace partition_table = qos::storage::partition_table;

// One change at a time per disk (held across its disk commands, as the
// command locks are: interrupts stay as they are)
qos::SpinLock change_locks[ata::DISKS];

// A disk's sectors through the module's cache, for the editor
class DiskReader final : public partition_table::SectorReader {
public:
	explicit DiskReader(const Disk disk) : disk_{disk} {}

	std::uint64_t sectors() const override { return disks::sectors(disk_); }
	std::uint32_t block_sectors() const override { return disks::block_sectors(disk_); }
	bool read(const std::uint64_t lba, std::uint8_t *sector) override
	{
		return disks::read(disk_, lba, 1, std::span{reinterpret_cast<std::byte *>(sector), partition_table::SECTOR_SIZE});
	}

private:
	Disk disk_;
};

Change change_of(const partition_editor::Result result)
{
	switch (result) {
	case partition_editor::Result::DONE:
		return Change::DONE;
	case partition_editor::Result::UNREADABLE:
		return Change::UNREADABLE;
	case partition_editor::Result::NO_TABLE:
		return Change::NO_TABLE;
	case partition_editor::Result::NO_SUCH_PARTITION:
		return Change::NO_SUCH_PARTITION;
	case partition_editor::Result::OUT_OF_BOUNDS:
		return Change::OUT_OF_BOUNDS;
	case partition_editor::Result::OVERLAPS:
		return Change::OVERLAPS;
	case partition_editor::Result::NO_FREE_ENTRY:
		return Change::NO_FREE_ENTRY;
	case partition_editor::Result::LOGICAL:
		return Change::LOGICAL;
	case partition_editor::Result::BAD_TYPE:
		return Change::BAD_TYPE;
	case partition_editor::Result::BAD_NAME:
		return Change::BAD_NAME;
	case partition_editor::Result::DISK_TOO_SMALL:
		return Change::DISK_TOO_SMALL;
	case partition_editor::Result::NOT_WHOLE_BLOCKS:
		return Change::NOT_WHOLE_BLOCKS;
	}
	return Change::BAD_REQUEST;
}

Change refusal_of(const Use use)
{
	return use == Use::ROOT ? Change::HOLDS_ROOT : Change::MOUNTED;
}

bool fill_random(std::uint8_t *bytes, const std::size_t size)
{
	return randomness::fill(std::span{reinterpret_cast<char *>(bytes), size});
}

bool make_guid(std::uint8_t (&guid)[16])
{
	if (!fill_random(guid, sizeof(guid))) {
		return false;
	}
	partition_editor::mark_random_guid(guid);
	return true;
}

// "ata: disk 1: partition table changed by program 12 (add)"
void log_change(const Disk disk, const std::string_view what)
{
	qos::TextLine line;
	line.add("ata: disk ").add_number(static_cast<std::uint32_t>(disk)).add(": partition table changed by program ")
		.add_number(programs::current()).add(" (").add(what).add(")\n");
	debug::print(line.view());
}

// The disk's table loaded, edit(editor) made, checked against the claims,
// written, flushed and read again
template <typename Edit>
Change change_table(const Disk disk, const std::string_view what, const Edit &edit)
{
	const auto number = static_cast<std::uint32_t>(disk);
	if (number >= ata::DISKS || disks::sectors(disk) == 0) {
		return Change::NO_DISK;
	}
	if (!disks::is_writable(disk)) {
		return Change::READ_ONLY;
	}
	const qos::SpinLock::HoldKeepingInterrupts hold{change_locks[number]};
	DiskReader reader{disk};
	partition_editor::Editor editor;
	auto result = change_of(editor.load(reader));
	if (result == Change::DONE) {
		result = edit(editor);
	}
	if (result != Change::DONE) {
		return result;
	}
	for (const auto &claim : claims::of(disk)) {
		if (!editor.leaves_alone(claim.first_sector, claim.sectors)) {
			return refusal_of(claim.use);
		}
	}
	bool is_written = true;
	for (const auto &run : editor.runs()) {
		const auto count = static_cast<std::uint32_t>(run.bytes.size() / partition_table::SECTOR_SIZE);
		is_written = disks::write_table(disk, run.first_sector, count, run.bytes) && is_written;
	}
	is_written = disks::flush(disk) && is_written;
	disks::read_table_again(disk);	// also after a failure: what is on the disk now counts
	log_change(disk, what);
	return is_written ? Change::DONE : Change::WRITE_FAILED;
}

// The partition by number, if programs may write it (not claimed)
Change writable_partition(const Disk disk, const std::uint32_t number, partition_table::Partition &partition)
{
	if (static_cast<std::uint32_t>(disk) >= ata::DISKS || disks::sectors(disk) == 0) {
		return Change::NO_DISK;
	}
	if (!disks::is_writable(disk)) {
		return Change::READ_ONLY;
	}
	if (!disks::numbered_partition(disk, number, partition)) {
		return Change::NO_SUCH_PARTITION;
	}
	if (const auto use = claims::overlapping(disk, partition.first_sector, partition.sectors)) {
		return refusal_of(*use);
	}
	return Change::DONE;
}

} // namespace ata::table_changes::detail

namespace ata::table_changes {

Change create(const Disk disk, const Scheme scheme)
{
	if (scheme == Scheme::MBR) {
		std::uint32_t signature = 0;
		if (!detail::fill_random(reinterpret_cast<std::uint8_t *>(&signature), sizeof(signature))) {
			return Change::NO_RANDOMNESS;
		}
		return detail::change_table(disk, "new MBR", [&](qos::storage::partition_editor::Editor &editor) {
			return detail::change_of(editor.create_mbr(signature != 0 ? signature : 1));
		});
	}
	if (scheme == Scheme::GPT) {
		std::uint8_t guid[16];
		if (!detail::make_guid(guid)) {
			return Change::NO_RANDOMNESS;
		}
		return detail::change_table(disk, "new GPT", [&](qos::storage::partition_editor::Editor &editor) {
			return detail::change_of(editor.create_gpt(guid));
		});
	}
	return Change::BAD_REQUEST;
}

Change add(const Disk disk, qos::storage::partition_editor::NewPartition partition)
{
	if (!detail::make_guid(partition.unique_guid)) {
		return Change::NO_RANDOMNESS;
	}
	return detail::change_table(disk, "add", [&](qos::storage::partition_editor::Editor &editor) {
		std::uint32_t number = 0;
		return detail::change_of(editor.add(partition, number));
	});
}

Change remove(const Disk disk, const std::uint32_t number)
{
	return detail::change_table(disk, "remove", [&](qos::storage::partition_editor::Editor &editor) {
		return detail::change_of(editor.remove(number));
	});
}

Change set_type(const Disk disk, const std::uint32_t number, const qos::storage::partition_editor::PartitionType &type)
{
	return detail::change_table(disk, "type", [&](qos::storage::partition_editor::Editor &editor) {
		return detail::change_of(editor.set_type(number, type));
	});
}

Change set_active(const Disk disk, const std::uint32_t number, const bool is_active)
{
	return detail::change_table(disk, "active", [&](qos::storage::partition_editor::Editor &editor) {
		return detail::change_of(editor.set_active(number, is_active));
	});
}

Change write_volume(const Disk disk, const std::uint32_t number, const std::uint64_t lba, const std::uint32_t count,
	const std::span<const std::byte> data)
{
	if (static_cast<std::uint32_t>(disk) >= ata::DISKS) {
		return Change::NO_DISK;
	}
	// The table can't change meanwhile
	const qos::SpinLock::HoldKeepingInterrupts hold{detail::change_locks[static_cast<std::uint32_t>(disk)]};
	qos::storage::partition_table::Partition partition{};
	const auto allowed = detail::writable_partition(disk, number, partition);
	if (allowed != Change::DONE) {
		return allowed;
	}
	if (lba >= partition.sectors || count > partition.sectors - lba || data.size() / 512 < count) {
		return Change::OUT_OF_BOUNDS;
	}
	return disks::write(disk, partition.first_sector + lba, count, data) ? Change::DONE : Change::WRITE_FAILED;
}

Change finish_volume(const Disk disk, const std::uint32_t number)
{
	if (static_cast<std::uint32_t>(disk) >= ata::DISKS) {
		return Change::NO_DISK;
	}
	qos::storage::partition_table::Partition partition{};
	{
		const qos::SpinLock::HoldKeepingInterrupts hold{detail::change_locks[static_cast<std::uint32_t>(disk)]};
		const auto allowed = detail::writable_partition(disk, number, partition);
		if (allowed != Change::DONE) {
			return allowed;
		}
		if (!disks::flush(disk)) {
			return Change::WRITE_FAILED;
		}
	}
	disks::volume_written(disk, partition.first_sector, partition.sectors);
	return Change::DONE;
}

} // namespace ata::table_changes
