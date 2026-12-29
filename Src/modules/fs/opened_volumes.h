#pragma once
// The volume on a partition, of whichever file system fs knows (FAT16,
// FAT32, ext4), opened with the layer that serves it (opened_volumes.cpp;
// volume_mounts.cpp mounts it)
#include "layers/layer.h"

#include "qos/modules/ata.h"
#include "qos/modules/fs.h"

#include <cstdint>
#include <memory>
#include <string_view>

namespace fs::opened_volumes {

class OpenedVolume {
public:
	virtual ~OpenedVolume() = default;
	// Changes not on the disk yet put there: all, or those that waited long
	// enough (often, on the boot processor, waiting for nothing). FAT has
	// none: what it writes goes to ata at once.
	virtual bool commit();
	virtual void commit_late();
	// Everything on the disk, for the unmount; nobody uses the layer any more
	virtual bool close();
	virtual layers::Layer &layer() = 0;
	virtual VolumeKind kind() const = 0;
	virtual bool is_read_only() const = 0;
	// What fs prints about it, after purpose ("backup: ")
	virtual void print(std::string_view purpose) const = 0;
};

struct Opening {
	std::unique_ptr<OpenedVolume> volume;	// if result is DONE
	MountResult result;
};

// The volume in sectors first_sector.. of disk, for the mount point point.
// is_read_only: asked for; an ext4 volume may be anyway.
Opening open(ata::Disk disk, std::uint32_t first_sector, std::uint32_t sectors, std::string_view point, bool is_read_only);

} // namespace fs::opened_volumes
