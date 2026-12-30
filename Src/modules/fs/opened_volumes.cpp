// The volume on a partition, of whichever file system (opened_volumes.h)
#include "opened_volumes.h"

#include "ext4/ext4_device.h"
#include "ext4/ext4_volume.h"
#include "fat/fat_files.h"
#include "layers/ext4_layer.h"
#include "layers/fat_layer.h"

#include "qos/text_line.h"
#include "qos/modules/ata.h"
#include "qos/modules/debug.h"
#include "qos/modules/fs.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <optional>
#include <span>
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

class PartitionDevice final : public ext4::Device {
public:
	PartitionDevice(const ata::Disk disk, const std::uint32_t first_sector) : disk_{disk}, first_sector_{first_sector} {}

	bool read(const std::uint64_t sector, const std::span<std::byte> out) override
	{
		return ata::read(disk_, first_sector_ + sector, count_of(out.size()), out);
	}
	bool write(const std::uint64_t sector, const std::span<const std::byte> data) override
	{
		return ata::write(disk_, first_sector_ + sector, count_of(data.size()), data);
	}
	bool flush() override { return ata::flush(disk_); }

private:
	static std::uint32_t count_of(const std::size_t size) { return static_cast<std::uint32_t>(size / ext4::SECTOR_SIZE); }

	ata::Disk disk_;
	std::uint32_t first_sector_;
};

class Ext4Volume final : public OpenedVolume {
public:
	Ext4Volume(const ata::Disk disk, const std::uint32_t first_sector) : disk_{disk}, first_sector_{first_sector}, device_{disk, first_sector}
	{
	}

	ext4::Refusal open(const std::uint32_t sectors, const std::string_view point, const bool is_read_only)
	{
		const auto refusal = volume_.open(device_, sectors, !is_read_only);
		if (refusal == ext4::Refusal::NONE) {
			reason_ = is_read_only ? "" : !device_.flush() ? "a disk that can't be written" : volume_.read_only_reason();
			layer_.emplace(volume_, point, is_read_only || !reason_.empty());
		}
		return refusal;
	}

	layers::Layer &layer() override { return *layer_; }
	VolumeKind kind() const override { return VolumeKind::EXT4; }
	bool is_read_only() const override { return layer_->is_read_only(); }
	bool commit() override { return layer_->commit(); }
	void commit_late() override { layer_->commit_late(); }
	bool close() override { return layer_->close(); }
	void print(const std::string_view purpose) const override
	{
		qos::TextLine line;
		line.add("fs: ").add(purpose).add("ext4 on disk ").add_number(static_cast<std::uint32_t>(disk_));
		line.add(", partition at sector ").add_number(first_sector_).add(", label ").add(volume_.label());
		line.add(", ").add_number(volume_.layout().blocks).add(" blocks of ").add_number(volume_.layout().block_size).add(" bytes");
		if (volume_.has_been_replayed()) {
			line.add("; it was cut off: its journal replayed");
		}
		if (!reason_.empty()) {
			line.add("; read-only: ").add(reason_);
		}
		line.add("\n");
		debug::print(line.view());
	}

private:
	ata::Disk disk_;
	std::uint32_t first_sector_;
	PartitionDevice device_;
	ext4::Volume volume_;
	std::string_view reason_;	// for being read-only when that wasn't asked for
	std::optional<layers::Ext4Layer> layer_;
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

bool OpenedVolume::commit()
{
	return true;
}

void OpenedVolume::commit_late()
{
}

bool OpenedVolume::close()
{
	return true;
}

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
	auto ext4 = std::unique_ptr<detail::Ext4Volume>{new (std::nothrow) detail::Ext4Volume{disk, first_sector}};
	if (ext4 == nullptr) {
		return {nullptr, MountResult::NO_MEMORY};
	}
	const auto result = detail::result_of(ext4->open(sectors, point, is_read_only));
	if (result != MountResult::DONE) {
		return {nullptr, result};
	}
	return {std::move(ext4), MountResult::DONE};
}

} // namespace fs::opened_volumes
