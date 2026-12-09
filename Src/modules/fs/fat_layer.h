#pragma once
// A FAT volume as a layer of the module fs (fat_layer.cpp): the data
// partition, mounted at data for every program (mounts::mount_for_everyone).
// The same files for every program; FAT keeps no "executable" (every file
// counts as one: fat_files.h).
#include "fat_volume.h"
#include "layer.h"

namespace fs::layers {

// The FAT layer, serving volume from now on
Layer &fat_layer(fat::Volume &volume);

} // namespace fs::layers
