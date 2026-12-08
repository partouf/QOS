#pragma once
// The mount table of the module fs (Docs/FsLayers.md): per program, which
// layer is at which mount point. Looked up for every path an export of fs
// gets; a program that mounted nothing (no program, while nobody has)
// costs one check. A program's mounts are forgotten when it ends
// (programs::TOPIC, ENDED: forget_ended()), and its layers drop what they
// held for it.
#include "layer.h"

#include "qos/modules/fs.h"

#include <cstdint>
#include <optional>
#include <string_view>

namespace fs::mounts {

constexpr std::uint32_t PER_PROGRAM = 8;	// mount points of one program
constexpr std::uint32_t SLOTS = 256;		// of all programs together
constexpr std::uint32_t POINT_LIMIT = 15;	// bytes of a mount point's name

// A path under one of the program's mount points: its layer, and the path
// relative to the point (a part of the path given: "" for the point itself)
struct Found {
	layers::Layer *layer;
	std::string_view relative;
};

// The program's mount that path is under (the point itself or below it)
std::optional<Found> find(std::uint32_t program, std::string_view path);

// A path under one of the calling program's mount points: also the program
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

// The program's mount point index (from 0), as a directory entry for the
// root's listing; false past the last
bool point_entry(std::uint32_t program, std::uint32_t index, Entry &entry);

// The mounts of programs that ended forgotten (called at every export)
void forget_ended();

} // namespace fs::mounts
