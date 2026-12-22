#pragma once
// What other modules use of the module ata's disks (ata::claim): fs claims
// the sectors of the root's file system and of the volumes it mounts, and
// table_changes.h refuses what would touch them. Kept until released (fs
// unmounting a volume) or the machine restarts, under a lock of their own.
#include "qos/modules/ata.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace ata::claims {

struct Claim {
	std::uint64_t first_sector;
	std::uint64_t sectors;
	Use use;
};

// The list made (in init(), before anyone claims)
void start();

bool add(Disk disk, std::uint64_t first_sector, std::uint64_t sectors, Use use);
// One claim of exactly these sectors taken back; false if there is none
bool remove(Disk disk, std::uint64_t first_sector, std::uint64_t sectors);
// A copy of disk's claims
std::vector<Claim> of(Disk disk);
// The use of the first claim of disk that overlaps sectors first_sector..
std::optional<Use> overlapping(Disk disk, std::uint64_t first_sector, std::uint64_t sectors);

} // namespace ata::claims
