#pragma once
// Disks whose medium comes and goes (fs::add_disk: a card reader, a USB
// stick), each a layer of the module fs, mounted for every program. What is
// in it is asked at every use; another medium is opened then: the first FAT
// volume on it, the whole disk's or a partition's. Without one the place is
// an empty directory. Read only for now.
#include "qos/modules/fs.h"

namespace fs::layers {

bool add_disk(const RemovableDisk &disk);

} // namespace fs::layers
