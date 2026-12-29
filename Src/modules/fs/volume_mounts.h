#pragma once
// The volumes of partitions mounted for every program (volume_mounts.cpp,
// qos/modules/fs.h "Volumes of other partitions"): the boot disk's data
// partition (disk.cpp mounts it, this keeps it on the list), those of
// fs::MOUNTS_FILE at boot and those of fs::mount_volume. Each holds its
// partition: one mount per partition, its sectors claimed (ata::claim).
#include "mount_lines.h"

#include "qos/modules/ata.h"
#include "qos/modules/fs.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace fs::volume_mounts {

// The list made (fs's init, before the data partition is looked for)
void start();

// partition of disk, as the data partition: true if it is on the list now,
// false if it is mounted already (by MOUNTS_FILE or mount_volume); then
// data_mounted() or data_failed()
bool reserve_for_data(ata::Disk disk, const ata::Partition &partition);
void data_mounted(ata::Disk disk, const ata::Partition &partition, VolumeKind kind);
void data_failed(ata::Disk disk, const ata::Partition &partition);

// fs::MOUNTS_FILE's mounts, if its clearance allows (fs's init, after the data
// partition); what can't be mounted is said on the screen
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
