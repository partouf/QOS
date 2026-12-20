#pragma once
// The mount table of the module fs (Docs/FsLayers.md): per program, which
// layer is at which mount point. Looked up for every path an export of fs
// gets; a program that mounted nothing (no program, while nobody has)
// costs one check. A program's mounts are forgotten when it ends
// (programs::TOPIC, ENDED: forget_ended()), and its layers drop what they
// held for it.
#include "layers/layer.h"

#include "listed.h"
#include "qos/modules/fs.h"

#include <cstdint>
#include <optional>
#include <string_view>

namespace fs::mounts {

constexpr std::uint32_t PER_PROGRAM = 8;	// mount points of one program
constexpr std::uint32_t SLOTS = 256;		// of all programs together
constexpr std::uint32_t POINT_LIMIT = 15;	// bytes of a mount point's name
constexpr std::uint32_t FOR_EVERYONE = 8;	// mount points of every program

// A path under one of the program's mount points: its layer, and the path
// relative to the point (a part of the path given: "" for the point itself)
struct Found {
	layers::Layer *layer;
	std::string_view relative;
	std::uint32_t holder;	// whose files there: what the layer calls program
};

// The program's mount that path is under (the point itself or below it):
// its own first, then the ones of every program (also for programs::NONE,
// the kernel and modules)
std::optional<Found> find(std::uint32_t program, std::string_view path);

// layer at point for every program, from now on (fs's init: the data
// partition); false if the point is taken or there are FOR_EVERYONE. A
// program can neither unmount it nor mount another layer there.
bool mount_for_everyone(std::string_view point, layers::Layer &layer);

// A path under one of the calling program's mount points: also whose files
// the layer has there (its own, or with a copy those of its original)
struct Mounted {
	layers::Layer *layer;
	std::string_view relative;
	std::uint32_t program;
};

// The caller's mount that path is under (the mounts of programs that
// ended are forgotten first)
std::optional<Mounted> of_caller(std::string_view path);

// fs::mount and fs::unmount for program (qos/modules/fs.h). A program
// mounts each layer at most once (a layer keeps its files by program).
bool mount(std::uint32_t program, std::string_view point, fs::Layer layer);
bool unmount(std::uint32_t program, std::string_view point);

// program, which has no mounts, gets those of from, with the same files in
// the memory layer: they are there until the last of the two ends
// (fs::inherit)
bool inherit(std::uint32_t program, std::uint32_t from);

// The program's mount point index (from 0), as a directory entry for the
// root's listing: its own, then the ones of every program; false past the
// last
bool point_entry(std::uint32_t program, std::uint32_t index, Listed &entry);

// The mounts of programs that ended forgotten, and the stream ends they held
// given back (called at every export)
void forget_ended();

// Whether programs that end are seen from now on (forget_ended): subscribed
// at the first mount or stream end held (streams::hold)
bool watch_endings();

} // namespace fs::mounts
