#pragma once
// The device layer of the module fs (fs::Layer::DEVICES,
// Docs/FsLayers.md): devices, mounted at dev by POSIX programs. Not
// stored: each name does what it is when read or written (null, zero,
// urandom, random). The same for every program; it holds nothing.
#include "layer.h"

namespace fs::layers {

// The one device layer
Layer &device_layer();

} // namespace fs::layers
