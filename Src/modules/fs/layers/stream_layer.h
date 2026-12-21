#pragma once
// The stream layer of the module fs (Docs/FsLayers.md, fs::STREAMS): bytes
// on their way from one program to another, each stream a ring in memory.
// Mounted for every program; whose a stream is, its family says
// (programs::family), so the layer asks for that itself. Its ends are
// counted: those channels connects for standard streams (connect), and those
// programs hold themselves (hold).
#include "layers/layer.h"

#include "qos/modules/fs.h"

#include <cstdint>
#include <string_view>

namespace fs::layers {

// The one stream layer
Layer &stream_layer();

} // namespace fs::layers

namespace fs::streams {

// fs::connect and fs::disconnect, with the stream's name. program: the one
// that connects (starts the program the end goes to); once the name is
// removed, only to an end it holds (hold)
bool connect(std::uint32_t program, std::string_view name, StreamEnd end);
void disconnect(std::string_view name, StreamEnd end);

// fs::hold and fs::let_go for program, with the stream's name: ends a
// program holds itself, counted per program, so that they go back when it
// ends (forget_holds) and its copies get them too (inherit_holds)
bool hold(std::uint32_t program, std::string_view name, StreamEnd end);
void let_go(std::uint32_t program, std::string_view name, StreamEnd end);

// program holds what from holds, one more of each; false (and nothing
// held) if there is no room for them
bool inherit_holds(std::uint32_t program, std::uint32_t from);

// What the program held, given back: it ended
void forget_holds(std::uint32_t program);

} // namespace fs::streams
