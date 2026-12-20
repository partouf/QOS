// Disks whose medium comes and goes (removable_layer.h)
#include "layers/removable_layer.h"

#include "fat/fat16.h"
#include "fat/fat32.h"
#include "fat/fat_files.h"
#include "layers/layer.h"
#include "mounts.h"

#include "../ata/partition_table.h"

#include "qos/memory.h"
#include "qos/text_line.h"
#include "qos/modules/debug.h"
#include "qos/modules/uptime.h"
#include "qos/storage/block_device.h"

#include <algorithm>
#include <cstdint>
#include <new>
#include <span>
#include <string_view>

namespace fs::layers::removable::detail {

namespace partition_table = qos::storage::partition_table;

constexpr std::uint32_t SECTOR = 512;

// The sectors of one medium. Small reads (a FAT's, a directory's) take what
// is around them too and keep it: a command takes as long for 16KB as for one
// sector
class Blocks final : public qos::storage::BlockDevice, public partition_table::SectorReader {
public:
	void attach(const RemovableDisk &disk, const DiskState &state)
	{
		disk_ = &disk;
		state_ = state;
		for (auto &piece : pieces_) {
			piece.sectors = 0;
		}
	}

	std::uint32_t block_size() const override { return SECTOR; }
	std::uint32_t block_count() const override { return state_.sectors; }
	std::uint64_t sectors() const override { return state_.sectors; }

	bool read(const std::uint32_t lba, const std::uint32_t count, void *buffer) override
	{
		if (lba > state_.sectors || count > state_.sectors - lba) {
			return false;
		}
		const auto first = lba / PIECE * PIECE;
		if (count > SMALL || lba + count > first + PIECE) {
			return disk_->read(disk_->argument, state_.medium, lba, count, buffer);
		}
		auto *piece = std::ranges::find_if(pieces_,
			[first](const Piece &one) { return one.sectors != 0 && one.first == first; });
		if (piece == std::end(pieces_)) {
			piece = std::ranges::min_element(pieces_, {}, &Piece::used_at);	// the one longest unused
			piece->sectors = 0;
			const auto sectors = std::min(PIECE, state_.sectors - first);
			if (!disk_->read(disk_->argument, state_.medium, first, sectors, piece->bytes)) {
				return false;
			}
			piece->first = first;
			piece->sectors = sectors;
		}
		piece->used_at = ++uses_;
		memcpy(buffer, piece->bytes + (lba - first) * SECTOR, count * SECTOR);
		return true;
	}

	bool read(const std::uint64_t lba, std::uint8_t *const sector) override
	{
		return lba < state_.sectors && read(static_cast<std::uint32_t>(lba), 1, sector);
	}

	bool write(std::uint32_t, std::uint32_t, const void *) override { return false; }

private:
	static constexpr std::uint32_t PIECE = 32;	// sectors
	static constexpr std::uint32_t SMALL = 8;
	struct Piece {
		std::uint32_t first = 0;
		std::uint32_t sectors = 0;	// 0: nothing in it
		std::uint32_t used_at = 0;
		std::uint8_t bytes[PIECE * SECTOR];
	};

	const RemovableDisk *disk_ = nullptr;
	DiskState state_{};
	std::uint32_t uses_ = 0;
	Piece pieces_[4];
};

// What is opened of a medium
struct Opened {
	Blocks blocks;
	fat16::Volume fat16;
	fat32::Volume fat32;

	fat::Volume *open(const std::uint32_t first_sector, const std::uint32_t sectors)
	{
		if (fat16.open(blocks, first_sector, sectors) == fat::Refusal::NONE) {
			return &fat16;
		}
		return fat32.open(blocks, first_sector, sectors) == fat::Refusal::NONE ? &fat32 : nullptr;
	}
};

class RemovableLayer final : public Layer {
public:
	explicit RemovableLayer(const RemovableDisk &disk) : disk_{disk} {}

	std::string_view name() const { return disk_.name; }

	bool status(std::uint32_t, const std::string_view path, Listed &entry) override
	{
		if (path.empty()) {	// there, whatever is in it
			entry = entry_named({}, Type::DIRECTORY, NO_SIZE);
			return true;
		}
		const Use use{*this};
		return use.volume() != nullptr && fat_files::status(*use.volume(), path, entry);
	}

	std::uint32_t read(std::uint32_t, const std::string_view path, const std::uint32_t offset,
		const std::span<char> buffer) override
	{
		const Use use{*this};
		return use.volume() != nullptr ? fat_files::read(*use.volume(), path, offset, buffer) : NO_SIZE;
	}

	bool entry(std::uint32_t, const std::string_view directory, const std::uint32_t index, Listed &entry) override
	{
		const Use use{*this};
		return use.volume() != nullptr && fat_files::entry(*use.volume(), directory, index, entry);
	}

	bool space(std::uint32_t, Space &space) override
	{
		const Use use{*this};
		if (use.volume() == nullptr) {
			space = Space{VolumeKind::EMPTY, 1, 0, 0};
			return true;
		}
		return fat_files::space(*use.volume(), space);
	}

	bool set_flags(const std::uint32_t program, const std::string_view path, const std::uint32_t flags) override
	{
		return same_flags(*this, program, path, flags);
	}

	std::uint32_t write(std::uint32_t, std::string_view, std::uint32_t, std::span<const char>) override { return NO_SIZE; }
	bool create(std::uint32_t, std::string_view) override { return false; }
	bool make_directory(std::uint32_t, std::string_view) override { return false; }
	bool truncate(std::uint32_t, std::string_view, std::uint32_t) override { return false; }
	bool remove(std::uint32_t, std::string_view) override { return false; }
	bool rename(std::uint32_t, std::string_view, std::string_view) override { return false; }
	std::uint32_t target(std::uint32_t, std::string_view, std::span<char>) override { return NO_SIZE; }
	bool attach(std::uint32_t) override { return true; }
	void forget(std::uint32_t) override {}

private:
	// For the time of one call: nobody else uses the disk, which does one
	// thing at a time anyway, and who waits rests; what is in it is opened
	class Use {
	public:
		explicit Use(RemovableLayer &layer) : layer_{layer}
		{
			constexpr std::uint32_t REST = 200;	// microseconds
			while (__atomic_exchange_n(&layer_.is_taken_, 1, __ATOMIC_ACQUIRE) != 0) {
				uptime::nap(REST);
			}
			layer_.look();
		}
		~Use() { __atomic_store_n(&layer_.is_taken_, 0, __ATOMIC_RELEASE); }
		Use(const Use &) = delete;
		Use &operator=(const Use &) = delete;

		fat::Volume *volume() const { return layer_.volume_; }	// nullptr: none

	private:
		RemovableLayer &layer_;
	};

	void look()
	{
		DiskState state{};
		if (!disk_.look(disk_.argument, state)) {
			state = {};
		}
		if (state.medium == medium_) {
			return;
		}
		medium_ = state.medium;
		volume_ = nullptr;
		delete opened_;
		opened_ = state.medium != 0 ? new (std::nothrow) Opened : nullptr;
		if (opened_ != nullptr) {
			opened_->blocks.attach(disk_, state);
			volume_ = find_volume(state.sectors);
		}
		print(state);
	}

	fat::Volume *find_volume(const std::uint32_t sectors)
	{
		auto *const partitions = new (std::nothrow) partition_table::Partition[partition_table::MAX_PARTITIONS];
		if (partitions == nullptr) {
			return nullptr;
		}
		const auto table = partition_table::read(opened_->blocks, {partitions, partition_table::MAX_PARTITIONS});
		fat::Volume *found = nullptr;
		for (std::uint32_t i = 0; i < table.count && found == nullptr; ++i) {
			const auto &partition = partitions[i];
			if (partition.first_sector < sectors && partition.sectors <= sectors - partition.first_sector) {
				found = opened_->open(static_cast<std::uint32_t>(partition.first_sector),
					static_cast<std::uint32_t>(partition.sectors));
			}
		}
		delete[] partitions;
		return found != nullptr ? found : opened_->open(0, sectors);
	}

	void print(const DiskState &state) const
	{
		qos::TextLine line;
		line.add("fs: /").add(name()).add(": ");
		if (state.medium == 0) {
			line.add("taken out");
		} else if (volume_ == nullptr) {
			line.add("no FAT volume on it (").add_number(state.sectors / 2048).add(" MB)");
		} else {
			line.add(volume_->kind()).add(", label ").add(volume_->label()).add(", ").add_number(state.sectors / 2048).add(" MB");
		}
		debug::print(line.add("\n").view());
	}

	const RemovableDisk disk_;
	std::uint32_t is_taken_ = 0;
	std::uint32_t medium_ = 0;	// the one opened
	Opened *opened_ = nullptr;
	fat::Volume *volume_ = nullptr;	// in *opened_
};

} // namespace fs::layers::removable::detail

namespace fs::layers {

bool add_disk(const RemovableDisk &disk)
{
	if (disk.look == nullptr || disk.read == nullptr || disk.name[sizeof(disk.name) - 1] != '\0') {
		return false;
	}
	auto *const layer = new (std::nothrow) removable::detail::RemovableLayer{disk};	// for good
	if (layer == nullptr) {
		return false;
	}
	if (!mounts::mount_for_everyone(layer->name(), *layer)) {
		delete layer;
		return false;
	}
	return true;
}

} // namespace fs::layers
