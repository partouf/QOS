#pragma once
// The words that name a partition for fs::mount_volume and etc/mounts.conf
#include "qos/modules/ata.h"

#include <string>

namespace partition_ids {

// One that stays with the disk wherever it is attached: "guid GUID" (GPT) or
// "mbr SIGNATURE NUMBER"; "disk N partition M" if its MBR has no signature,
// or one that another disk has too
std::string id_of(ata::Disk disk, const ata::Table &table, const ata::Partition &partition);

} // namespace partition_ids
