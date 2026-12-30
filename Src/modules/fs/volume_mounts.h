#pragma once
// The volumes of partitions mounted for every program (volume_mounts.cpp,
// qos/modules/fs.h "Volumes of other partitions"): those of
// fs::MOUNTS_FILE at boot and those of fs::mount_volume. Each holds its
// partition: one mount per partition, its sectors claimed (ata::claim).
#include "mount_lines.h"

#include "qos/modules/ata.h"
#include "qos/modules/fs.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace fs::volume_mounts {

// The list made (fs's init)
void start();

// fs::MOUNTS_FILE's mounts, if its clearance allows (fs's init); what can't be mounted is said on the screen
void mount_configured();

// request mounted (fs::mount_volume, MOUNTS_FILE)
MountResult mount(const mount_lines::Request &request, VolumeOrigin origin);
MountResult unmount(std::string_view point);

// Changes the volumes hold back put on their disks: all of them
// (fs::commit_all), or in the background those that waited long enough
bool commit_all();
bool start_committing();	// from fs's init on

// fs::mounted_volume
bool listed(std::uint32_t index, MountedVolume &volume, std::span<char> name, std::span<char> id);

// What fs says about result: "no such partition"
std::string_view text_of(MountResult result);

} // namespace fs::volume_mounts
