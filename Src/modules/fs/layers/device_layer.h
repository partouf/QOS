#pragma once
// The device layer of the module fs (fs::Layer::DEVICES,
// Docs/FsLayers.md): devices, mounted at dev by POSIX programs. Not
// stored: each name does what it is when read or written (null, zero,
// urandom, random). The same for every program; it holds nothing.
#include "layers/layer.h"

#include <cstdint>
#include <string_view>

namespace fs::layers {

// fs::add_device
bool add_device(std::string_view name, std::uintptr_t write);

// The one device layer
Layer &device_layer();

} // namespace fs::layers
