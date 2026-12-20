#pragma once
// The memory layer of the module fs (fs::Layer::MEMORY, Docs/FsLayers.md):
// files and directories in memory, each program's own, gone when its mount
// is (a directory removed only when empty); at most fs::MEMORY_LIMIT bytes per program and
// TOTAL_LIMIT for all programs together (the kernel heap is 32MB).
#include "layers/layer.h"

#include <cstdint>

namespace fs::layers {

constexpr std::uint32_t MEMORY_TOTAL_LIMIT = 8 * 1024 * 1024;
constexpr std::uint32_t MEMORY_NAME_LIMIT = 255;

// The one memory layer (every program's files, told apart by program)
Layer &memory_layer();

} // namespace fs::layers
