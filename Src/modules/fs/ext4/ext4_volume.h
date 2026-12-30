#pragma once
// An ext4 volume, opened (Docs/Ext4.md): what is on its disk, and over it
// the running transaction, the metadata changed since the last commit().
// Changes are made with Change (ext4_change.h).
//
// Whoever reads holds a SharedLock::Reading of lock() for the whole of it
// (a lookup and what follows from it). Whoever changes, commits or closes is
// alone in that: a lock of the caller's, taken before lock().
#include "ext4/ext4_device.h"
#include "ext4/ext4_journal.h"
#include "ext4/ext4_reader.h"
#include "ext4/ext4_structures.h"
#include "shared_lock.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string_view>

namespace fs::ext4 {

// Why a volume isn't opened
enum class Refusal : std::uint8_t {
	NONE,
	NO_SUPERBLOCK,		// not ext2, ext3 or ext4
	NOT_SUPPORTED,		// features this reader doesn't know, or none of ext4's (ext2, ext3)
	NEEDS_RECOVERY,		// its journal must be replayed first, and may not or can't be
	DAMAGED,		// a field that can't be right, or a wrong checksum
	PAST_THE_END,		// bigger than the partition
};

// By group: a bit for each of its blocks
using GroupBits = std::map<std::uint32_t, Block>;

class Volume final : public Reader {
public:
	Volume() = default;

	// The volume on device, at most sectors long; one that was cut off gets
	// its journal replayed first if may_be_written. After anything but NONE
	// it can't be used.
	Refusal open(Device &device, std::uint64_t sectors, bool may_be_written);
	bool has_been_replayed() const { return has_been_replayed_; }

	std::string_view label() const;
	std::uint64_t free_blocks() const { return free_blocks_; }

	// Why it can't be changed; empty if it can
	std::string_view read_only_reason() const { return read_only_reason_; }

	SharedLock &lock() { return lock_; }

	bool has_failed() const { return has_failed_; }	// the disk did: no more changes
	bool has_changes() const { return !running_.empty() && !is_placed_; }
	// Whether blocks were freed that can be used only after a commit
	bool has_freed_blocks() const { return !freed_.empty() && !is_placed_; }

	// Everything changed so far on the medium, all of it or (after a cut)
	// nothing. false: the disk fails; the volume takes no more changes.
	bool commit(std::uint32_t now);
	// commit(), and the volume marked as left in good order
	bool close(std::uint32_t now);

private:
	friend class Change;

	bool read_metadata(std::uint64_t block, std::uint32_t offset, std::span<std::byte> out) override;
	bool read_blocks(std::uint64_t first, std::uint32_t count, std::span<std::byte> out) override;
	bool read_part(std::uint64_t block, std::uint32_t offset, std::span<std::byte> out) override;

	Refusal open_as_it_is(Device &device, std::uint64_t sectors);
	bool recover(bool is_to_replay);
	bool count_free();
	Refusal take_layout(const Superblock &superblock, std::uint64_t sectors);
	std::string_view reason_not_to_write(const Superblock &superblock) const;
	bool put_in_place();
	// The superblock on the disk saying whether the volume is being changed;
	// nothing else in it is touched
	bool mark(bool is_in_use);

	// Most blocks a transaction may have
	std::size_t capacity() const;
	// A finished change added to the running transaction
	bool merge(ChangedBlocks &&changed, GroupBits &&freed, std::int64_t free_blocks, std::uint32_t now);

	Blocks blocks_;
	Journal journal_;
	bool has_journal_ = false;
	bool is_marked_ = false;
	bool has_failed_ = false;
	bool was_cut_off_ = false;	// marked so when it was opened
	bool has_been_replayed_ = false;
	std::string_view read_only_reason_;
	std::uint64_t free_blocks_ = 0;
	char label_[16] = {};

	SharedLock lock_;		// what follows: changed under it, read under a Reading
	ChangedBlocks running_;
	GroupBits freed_;		// in the running transaction: not to be used yet
	bool is_placed_ = false;	// running_ is on the disk too: dropped when nobody reads
};

} // namespace fs::ext4
