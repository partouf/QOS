#pragma once
// QOS's volume, as it is in memory, onto a disk, and the disk's partition
// table with it. The disk must have been unlocked (ata::allow_writes). What
// fails is said.
#include "mbr_sector.h"

#include "qos/modules/ata.h"

#include <cstdint>
#include <optional>
#include <span>

namespace installer::boot_volume {

// What the installed QOS must not run at every boot (startup runs
// sbin/setup and sbin/survey when they are there)
bool remove_cd_programs();

std::optional<std::uint32_t> signature_of(std::uint32_t disk);

// Only the table, without boot code: its partitions can be used, and the disk
// doesn't boot. old: the disk's table before; a GPT is cleared
bool write_table(std::uint32_t disk, const ata::Table &old, std::uint32_t signature, std::span<const mbr_sector::Entry> entries);

// The volume, then sector 0 with the boot code and the table; read back and
// compared
bool write(std::uint32_t disk, const ata::Table &old, std::uint32_t volume_sectors, std::uint32_t signature,
	std::span<const mbr_sector::Entry> entries);

} // namespace installer::boot_volume
