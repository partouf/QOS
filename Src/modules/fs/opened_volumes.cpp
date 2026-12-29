// The volume on a partition, of whichever file system (opened_volumes.h)
#include "opened_volumes.h"

#include "block_devices.h"
#include "ext4/ext4_volume.h"
#include "fat/fat_files.h"
#include "layers/ext4_layer.h"
#include "layers/fat_layer.h"

#include "qos/text_line.h"
#include "qos/modules/ata.h"
#include "qos/modules/debug.h"
#include "qos/modules/fs.h"

#include <cstdint>
#include <memory>
#include <new>
#include <optional>
#include <string_view>

namespace fs::opened_volumes::detail {

class FatVolume final : public OpenedVolume {
public:
	bool open(const ata::Disk disk, const std::uint32_t first_sector, const std::uint32_t sectors, const std::string_view point,
		const bool is_read_only)
	{
		if (!opened_.open(disk, first_sector, sectors)) {
			return false;
		}
		is_read_only_ = is_read_only;
		layer_.emplace(*opened_.volume(), point, is_read_only);
		return true;
	}

	layers::Layer &layer() override { return *layer_; }
	VolumeKind kind() const override { return opened_.volume()->kind() == "FAT16" ? VolumeKind::FAT16 : VolumeKind::FAT32; }
	bool is_read_only() const override { return is_read_only_; }
	void print(const std::string_view purpose) const override
	{
		fat_files::print_opened(purpose, opened_.disk(), *opened_.volume());
	}

private:
	fat_files::OpenedVolume opened_;
	std::optional<layers::FatLayer> layer_;
	bool is_read_only_ = false;
};

class Ext4Volume final : public OpenedVolume {
public:
	ext4::Refusal open(const ata::Disk disk, const std::uint32_t first_sector, const std::uint32_t sectors)
	{
		disk_ = disk;
		blocks_.attach(disk, ata::sectors(disk));
		return volume_.open(blocks_, first_sector, sectors);
	}

	layers::Layer &layer() override { return layer_; }
	VolumeKind kind() const override { return VolumeKind::EXT4; }
	bool is_read_only() const override { return true; }
	void print(const std::string_view purpose) const override
	{
		qos::TextLine line;
		line.add("fs: ").add(purpose).add("ext4 on disk ").add_number(static_cast<std::uint32_t>(disk_));
		line.add(", partition at sector ").add_number(volume_.first_sector()).add(", label ").add(volume_.label());
		line.add(", ").add_number(volume_.block_count()).add(" blocks of ").add_number(volume_.block_size()).add(" bytes\n");
		debug::print(line.view());
	}

private:
	ata::Disk disk_{};
	block_devices::AtaBlocks blocks_;
	ext4::Volume volume_;
	layers::Ext4Layer layer_{volume_};
};

MountResult result_of(const ext4::Refusal refusal)
{
	switch (refusal) {
	case ext4::Refusal::NONE: return MountResult::DONE;
	case ext4::Refusal::NO_SUPERBLOCK: return MountResult::NO_FILE_SYSTEM;
	case ext4::Refusal::NOT_SUPPORTED: return MountResult::NOT_SUPPORTED;
	case ext4::Refusal::NEEDS_RECOVERY: return MountResult::NEEDS_RECOVERY;
	case ext4::Refusal::DAMAGED:
	case ext4::Refusal::PAST_THE_END: return MountResult::DAMAGED;
	}
	return MountResult::DAMAGED;
}

} // namespace fs::opened_volumes::detail

namespace fs::opened_volumes {

Opening open(const ata::Disk disk, const std::uint32_t first_sector, const std::uint32_t sectors, const std::string_view point,
	const bool is_read_only)
{
	auto fat = std::unique_ptr<detail::FatVolume>{new (std::nothrow) detail::FatVolume};
	if (fat == nullptr) {
		return {nullptr, MountResult::NO_MEMORY};
	}
	if (fat->open(disk, first_sector, sectors, point, is_read_only)) {
		return {std::move(fat), MountResult::DONE};
	}
	auto ext4 = std::unique_ptr<detail::Ext4Volume>{new (std::nothrow) detail::Ext4Volume};
	if (ext4 == nullptr) {
		return {nullptr, MountResult::NO_MEMORY};
	}
	const auto result = detail::result_of(ext4->open(disk, first_sector, sectors));
	if (result != MountResult::DONE) {
		return {nullptr, result};
	}
	return {std::move(ext4), MountResult::DONE};
}

} // namespace fs::opened_volumes
