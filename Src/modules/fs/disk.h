#pragma once
// The files of the disk (disk.cpp): everything not under one of the
// caller's mount points. The QOS file system QOS booted from (an ATA disk
// of the module ata, or the boot disk in memory), or, if another disk
// holds a FAT volume (FAT16 or FAT32, Docs/Fat16.md, Docs/Fat32.md) with
// QOS's modules (a directory mods), that volume instead: a test of FAT as QOS's file system (stage 2 still loads
// QKernel, pci, ata and fs from the QosFs on the boot disk).
#include "listed.h"
#include "qos/modules/fs.h"
#include "qos/abi/module_api.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace fs::disk {

// Finds the boot disk (and a FAT volume on another); false without one
bool attach(const qos::module_api::Environment &environment);

// The boot disk's events taken: after its partition table or a volume on
// it changed, the data partition mounted if there is one now and none was
// (mounts::forget_ended calls it, at every export)
void take_table_changes();

// Where the root's file system is (fs::root)
Root root();
// Raw sectors of the root's QOS file system (fs::root_sectors)
bool root_sectors(std::uint32_t lba, std::span<char> out);
// QKernel of the root's QOS file system replaced by image (fs::replace_kernel)
KernelReplacement replace_kernel(std::span<const char> image);
// The root's kind, size and free room (fs::space of "")
bool space(Space &space);

// What path names (the root, a directory or a file); false if nothing
bool status(std::string_view path, Listed &result);
std::uint64_t size(std::string_view path);	// NO_SIZE if not a file
// Bytes done, FAILED if it failed
std::uint32_t read(std::string_view path, std::uint64_t offset, std::span<char> buffer);
std::uint32_t write(std::string_view path, std::uint64_t offset, std::span<const char> data);
bool create(std::string_view path, std::uint32_t clearance);	// clearance: QOS format only (FAT keeps none)
// A new empty directory; on the QOS format in the root only
bool make_directory(std::string_view path);
bool truncate(std::string_view path, std::uint64_t size);
bool remove(std::string_view path);
bool rename(std::string_view from, std::string_view to);
// A file's Entry::flags (EXECUTABLE): on the QOS format its entry changes,
// on FAT (the test mode) its alias and attributes (fat::Volume::set_flags)
bool set_flags(std::string_view path, std::uint32_t flags);
// Entry index of a directory: its files; the root also lists QOS's
// directories after its files (QOS directories hang off the root only)
bool entry(std::string_view directory, std::uint32_t index, Listed &result);

} // namespace fs::disk
