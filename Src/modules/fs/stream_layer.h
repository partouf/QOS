#pragma once
// The stream layer of the module fs (Docs/FsLayers.md, fs::STREAMS): bytes
// on their way from one program to another, each stream a ring in memory.
// Mounted for every program; whose a stream is, its family says
// (programs::family), so the layer asks for that itself.
#include "layer.h"

#include "qos/modules/fs.h"

#include <cstdint>
#include <string_view>

namespace fs::layers {

// The one stream layer
Layer &stream_layer();

} // namespace fs::layers

namespace fs::streams {

// fs::connect and fs::disconnect, with the stream's name
bool connect(std::uint32_t program, std::string_view name, StreamEnd end);
void disconnect(std::string_view name, StreamEnd end);

} // namespace fs::streams
