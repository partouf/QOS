#pragma once
// The journal of an ext4 volume (jbd2's, Docs/Ext4.md): blocks to
// change go here first, so that a cut leaves either none or all of them in
// place once the journal is replayed (replay(), or Linux). One
// transaction at a time: begin() and finish() put it here, and once its
// blocks are in place clear() empties the journal again. So nothing in it is
// ever older than what is in place, and no block needs to be revoked.
#include "ext4/ext4_device.h"
#include "ext4/ext4_reader.h"

#include <cstdint>
#include <map>
#include <span>
#include <vector>

namespace fs::ext4 {

using ChangedBlocks = std::map<std::uint64_t, Block>;	// by where they belong

class Journal {
public:
	constexpr Journal() = default;

	enum class State : std::uint8_t {
		EMPTY,
		TO_REPLAY,
		UNKNOWN,	// can't be read, or not in a way known here
	};
	// Its superblock read, and where its blocks are
	State open(Reader &reader, std::uint32_t inode, Blocks blocks);
	// Every whole transaction in it put in place, Linux's too, on a volume of
	// volume_blocks. false: something in it is damaged, or the disk failed;
	// it can be replayed again. Not empty until clear(), after a flush.
	bool replay(std::uint64_t volume_blocks);
	bool is_to_replay() const { return is_to_replay_; }
	bool can_be_written() const { return can_be_written_; }

	// Blocks that fit in a transaction
	std::uint32_t capacity() const;

	// changed in the journal, which says that it isn't empty; it counts only
	// after finish(). A flush is the caller's before that, and after it.
	bool begin(const ChangedBlocks &changed);
	bool finish(std::uint32_t now);
	bool clear();	// everything is in place, on the medium

private:
	struct Log;	// what replay() finds
	bool read_log(Log &log);
	enum class Descriptor : std::uint8_t { GOOD, DAMAGED, UNFINISHED };
	Descriptor read_descriptor(Log &log, std::span<const std::byte> bytes, std::uint32_t &at, std::uint32_t &left);
	bool read_revoked(Log &log, std::span<const std::byte> bytes) const;
	bool is_committed_later(std::uint32_t at, std::uint32_t left);
	bool is_good_commit(std::span<const std::byte> bytes) const;
	std::uint32_t next_in_log(std::uint32_t block) const { return block + 1 < length_ ? block + 1 : first_; }

	std::uint64_t place_of(std::uint32_t block) const;	// block of the journal: on the volume
	std::uint32_t blocks_per_descriptor() const;
	bool write_superblock(std::uint32_t start);
	void put_tag(std::span<std::byte> descriptor, std::uint32_t at, std::uint64_t number, std::uint32_t flags,
		std::span<const std::byte> logged) const;
	bool has_checksums() const { return layout_.has_checksums; }

	Layout layout_;
	Blocks blocks_;
	std::vector<Run> runs_;		// where the journal's blocks are, in order
	Block superblock_;
	std::uint32_t length_ = 0;	// blocks
	std::uint32_t first_ = 0;	// that the log may use
	std::uint32_t start_ = 0;	// of the log to replay
	std::uint32_t sequence_ = 0;	// the next transaction's
	std::uint32_t end_ = 0;		// where the commit block of the one begun goes
	std::uint32_t seed_ = 0;
	bool is_wide_ = false;
	bool is_to_replay_ = false;
	bool can_be_written_ = false;
};

} // namespace fs::ext4
