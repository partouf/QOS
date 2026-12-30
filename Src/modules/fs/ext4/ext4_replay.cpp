// The replay of an ext4 volume's journal (ext4_journal.h)
#include "ext4/ext4_journal.h"

#include "ext4/ext4_checksums.h"
#include "ext4/ext4_device.h"
#include "ext4/ext4_journal_structures.h"
#include "ext4/ext4_reader.h"
#include "ext4/ext4_structures.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <new>
#include <span>

namespace fs::ext4::detail {

// A transaction's number against another's: they wrap
bool is_later(const std::uint32_t sequence, const std::uint32_t other)
{
	return static_cast<std::int32_t>(sequence - other) > 0;
}

struct Logged {
	std::uint32_t at;	// block of the journal
	std::uint32_t sequence;
	std::uint32_t checksum;
	bool is_escaped;
};

} // namespace fs::ext4::detail

namespace fs::ext4 {

struct Journal::Log {
	// By where the block belongs: the last one logged, and the last
	// transaction that revoked it
	std::map<std::uint64_t, detail::Logged> blocks;
	std::map<std::uint64_t, std::uint32_t> revoked;
	// The transaction being read: nothing counts before its commit block
	std::map<std::uint64_t, detail::Logged> new_blocks;
	std::map<std::uint64_t, std::uint32_t> new_revoked;

	bool is_wide = false;
	bool has_checksums_2 = false;	// 16 bits a block
	bool has_checksums_3 = false;

	bool has_checksums() const { return has_checksums_2 || has_checksums_3; }
	std::uint32_t tail() const { return has_checksums() ? sizeof(detail::Big32) : 0; }
	std::uint32_t tag_size() const
	{
		if (has_checksums_3) {
			return sizeof(detail::Tag3);
		}
		return static_cast<std::uint32_t>((is_wide ? sizeof(detail::Tag) : offsetof(detail::Tag, high))
			+ (has_checksums_2 ? sizeof(std::uint16_t) : 0));
	}
	// Of a descriptor or revoke block, whose checksum is its last 4 bytes
	bool is_good(const std::uint32_t seed, const std::span<const std::byte> bytes) const
	{
		if (!has_checksums()) {
			return true;
		}
		const auto crc = checksums::crc32c(seed, bytes.first(bytes.size() - tail()));
		return detail::crc_with(crc, detail::Big32{0u}) == *view_of<detail::Big32>(bytes.last(tail()));
	}
};

bool Journal::is_good_commit(const std::span<const std::byte> bytes) const
{
	auto commit = *view_of<detail::CommitBlock>(bytes);
	const std::uint32_t checksum = commit.checksum[0];
	commit.checksum[0] = 0;
	return checksums::crc32c(detail::crc_with(seed_, commit), bytes.subspan(sizeof(commit))) == checksum;
}

// The blocks a descriptor block tells of; at and left moved past them
Journal::Descriptor Journal::read_descriptor(Log &log, const std::span<const std::byte> bytes, std::uint32_t &at, std::uint32_t &left)
{
	if (!log.is_good(seed_, bytes)) {
		return Descriptor::DAMAGED;
	}
	const auto size = log.tag_size();
	for (std::size_t tag_at = sizeof(detail::JournalHeader); tag_at + size + log.tail() <= bytes.size();) {
		const auto tag = bytes.subspan(tag_at, size);
		std::uint32_t low = 0;
		std::uint32_t high = 0;
		std::uint32_t flags = 0;
		std::uint32_t checksum = 0;
		if (log.has_checksums_3) {
			const auto &tag3 = *view_of<detail::Tag3>(tag);
			low = tag3.low;
			high = tag3.high;
			flags = tag3.flags;
			checksum = tag3.checksum;
		} else {
			detail::Tag older;
			std::memcpy(&older, tag.data(), log.is_wide ? sizeof(older) : offsetof(detail::Tag, high));
			low = older.low;
			high = log.is_wide ? static_cast<std::uint32_t>(older.high) : 0;
			flags = older.flags;
			checksum = older.checksum;
		}
		if (left == 0) {
			return Descriptor::UNFINISHED;
		}
		log.new_blocks.insert_or_assign(wide(log.is_wide ? high : 0, low),
			detail::Logged{at, sequence_, checksum, (flags & detail::ESCAPED) != 0});
		at = next_in_log(at);
		--left;
		if ((flags & detail::LAST) != 0) {
			break;
		}
		tag_at += size + ((flags & detail::SAME_UUID) == 0 ? detail::UUID_SIZE : 0);
	}
	return Descriptor::GOOD;
}

bool Journal::read_revoked(Log &log, const std::span<const std::byte> bytes) const
{
	const std::uint32_t used = view_of<detail::RevokedHeader>(bytes)->bytes;
	if (!log.is_good(seed_, bytes) || used > bytes.size() - log.tail()) {
		return false;
	}
	const std::uint32_t size = log.is_wide ? 2 * sizeof(detail::Big32) : sizeof(detail::Big32);
	for (std::uint32_t at = sizeof(detail::RevokedHeader); at + size <= used; at += size) {
		const std::uint32_t first = *view_of<detail::Big32>(bytes.subspan(at));
		const auto number = log.is_wide ? wide(first, *view_of<detail::Big32>(bytes.subspan(at + sizeof(detail::Big32))))
			: std::uint64_t{first};
		log.new_revoked.insert_or_assign(number, sequence_);
	}
	return true;
}

// Whether the transaction being read has its commit block further on: then
// a block of it that is wrong was damaged, not cut off
bool Journal::is_committed_later(std::uint32_t at, std::uint32_t left)
{
	const Block block{new (std::nothrow) std::byte[layout_.block_size]};
	if (block == nullptr) {
		return true;
	}
	const std::span bytes{block.get(), layout_.block_size};
	for (; left != 0; --left, at = next_in_log(at)) {
		if (!blocks_.read(place_of(at), bytes)) {
			return true;
		}
		const auto &header = *view_of<detail::JournalHeader>(bytes);
		if (header.magic == detail::JOURNAL_MAGIC && header.sequence == sequence_
			&& header.kind == static_cast<std::uint32_t>(detail::JournalBlock::COMMIT) && is_good_commit(bytes)) {
			return true;
		}
	}
	return false;
}

// Every transaction with its commit block; sequence_ is then that of the
// first without
bool Journal::read_log(Log &log)
{
	const Block block{new (std::nothrow) std::byte[layout_.block_size]};
	if (block == nullptr) {
		return false;
	}
	const std::span bytes{block.get(), layout_.block_size};
	auto at = start_;
	for (auto left = length_ - first_; left != 0;) {
		if (!blocks_.read(place_of(at), bytes)) {
			return false;
		}
		const auto &header = *view_of<detail::JournalHeader>(bytes);
		if (header.magic != detail::JOURNAL_MAGIC || header.sequence != sequence_) {
			return true;
		}
		at = next_in_log(at);
		--left;
		switch (static_cast<detail::JournalBlock>(static_cast<std::uint32_t>(header.kind))) {
		case detail::JournalBlock::DESCRIPTOR:
			switch (read_descriptor(log, bytes, at, left)) {
			case Descriptor::GOOD: break;
			case Descriptor::DAMAGED: return !is_committed_later(at, left);
			case Descriptor::UNFINISHED: return true;
			}
			break;
		case detail::JournalBlock::REVOKED:
			if (!read_revoked(log, bytes)) {
				return !is_committed_later(at, left);
			}
			break;
		case detail::JournalBlock::COMMIT:
			if (log.has_checksums() && !is_good_commit(bytes)) {
				return true;
			}
			for (const auto &[number, logged] : log.new_blocks) {
				log.blocks.insert_or_assign(number, logged);
			}
			for (const auto &[number, sequence] : log.new_revoked) {
				log.revoked.insert_or_assign(number, sequence);
			}
			log.new_blocks.clear();
			log.new_revoked.clear();
			++sequence_;
			break;
		default: return true;
		}
	}
	return true;
}

bool Journal::replay(const std::uint64_t volume_blocks)
{
	const std::uint32_t features = view_of<detail::JournalSuperblock>(
		std::span<const std::byte>{superblock_.get(), layout_.block_size})->incompatible;
	Log log;
	log.is_wide = (features & detail::WIDE_NUMBERS) != 0;
	log.has_checksums_2 = (features & detail::CHECKSUMS_2) != 0;
	log.has_checksums_3 = (features & detail::CHECKSUMS_3) != 0;
	const Block block{new (std::nothrow) std::byte[layout_.block_size]};
	if (block == nullptr || !read_log(log)) {
		return false;
	}
	std::erase_if(log.blocks, [&](const auto &item) {
		const auto revoked = log.revoked.find(item.first);
		return revoked != log.revoked.end() && !detail::is_later(item.second.sequence, revoked->second);
	});
	if (!log.blocks.empty() && log.blocks.rbegin()->first >= volume_blocks) {
		return false;
	}
	const std::span bytes{block.get(), layout_.block_size};
	Gathering place{blocks_, layout_.block_size};
	for (const auto &[number, logged] : log.blocks) {
		if (!blocks_.read(place_of(logged.at), bytes)) {
			return false;
		}
		const auto checksum = checksums::crc32c(detail::crc_with(seed_, detail::Big32{logged.sequence}), bytes);
		if (log.has_checksums() && logged.checksum != (log.has_checksums_3 ? checksum : checksum & 0xFFFF)) {
			return false;
		}
		if (logged.is_escaped) {
			put_record(bytes, detail::Big32{detail::JOURNAL_MAGIC});
		}
		if (!place.add(number, bytes)) {
			return false;
		}
	}
	return place.finish();
}

} // namespace fs::ext4
