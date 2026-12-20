#pragma once
// The program layer of the module fs (fs::Layer::PROGRAM,
// Docs/FsLayers.md): the program itself, as links, mounted at proc by
// POSIX programs. A map per program of name to target, made when it
// mounts the layer: "exe" -> its file ("/bin/ls"). Seen as the directory
// self holding the links: proc/self/exe. Nothing can be written.
#include "layers/layer.h"

namespace fs::layers {

// The one program layer (every program's links, told apart by program)
Layer &program_layer();

} // namespace fs::layers
