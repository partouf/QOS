#pragma once
// The memory layer of the module fs (fs::Layer::MEMORY, Docs/FsLayers.md):
// files and directories in memory, each program's own, gone when its mount
// is (a directory removed only when empty). A file's contents are a held
// block of pages of QKernel's (qos/modules/memory.h), not on the kernel
// heap: they count against the DATA limit of the program whose /tmp it is.
#include "layers/layer.h"

#include <cstdint>

namespace fs::layers {

constexpr std::uint32_t MEMORY_NAME_LIMIT = 255;

// The one memory layer (every program's files, told apart by program)
Layer &memory_layer();

} // namespace fs::layers
