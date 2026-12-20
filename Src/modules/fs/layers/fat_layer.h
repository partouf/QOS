#pragma once
// A FAT volume as a layer of the module fs (fat_layer.cpp): the data
// partition, mounted at data for every program (mounts::mount_for_everyone).
// The same files for every program; executable as QOS marks it in the
// alias (fat::EXECUTABLE_EXTENSION, intentionally off-spec).
#include "fat/fat_volume.h"
#include "layers/layer.h"

namespace fs::layers {

// The FAT layer, serving volume from now on
Layer &fat_layer(fat::Volume &volume);

} // namespace fs::layers
