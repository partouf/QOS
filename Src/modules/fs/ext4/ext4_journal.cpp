// The journal of an ext4 volume (ext4_journal.h); its replay: ext4_replay.cpp
#include "ext4/ext4_journal.h"

#include "ext4/ext4_checksums.h"
#include "ext4/ext4_device.h"
#include "ext4/ext4_journal_structures.h"
#include "ext4/ext4_reader.h"
#include "ext4/ext4_structures.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace fs::ext4::detail {

std::uint32_t tag_size(const bool has_checksums, const bool is_wide)
{
	return has_checksums ? sizeof(Tag3) : is_wide ? sizeof(Tag) : offsetof(Tag, high);
}

} // namespace fs::ext4::detail

namespace fs::ext4 {

Journal::State Journal::open(Reader &reader, const std::uint32_t inode, const Blocks blocks)
{
	layout_ = reader.layout();
	blocks_ = blocks;
	Node node;
	Run run;
	if (!reader.node(inode, node) || !reader.run_at(node, 0, run) || run.is_zeros) {
		return State::UNKNOWN;
	}
	superblock_ = Block{new (std::nothrow) std::byte[layout_.block_size]};
	const std::span bytes{superblock_.get(), layout_.block_size};
	if (superblock_ == nullptr || !blocks_.read(run.start, bytes)) {
		return State::UNKNOWN;
	}
	const auto &superblock = *view_of<detail::JournalSuperblock>(bytes);
	if (superblock.header.magic != detail::JOURNAL_MAGIC
		|| superblock.header.kind != static_cast<std::uint32_t>(detail::JournalBlock::SUPERBLOCK)
		|| superblock.block_size != layout_.block_size || superblock.first == 0 || superblock.first >= superblock.blocks
		|| superblock.blocks > node.inode.size() / layout_.block_size) {
		return State::UNKNOWN;
	}
	if ((superblock.incompatible & (detail::CHECKSUMS_2 | detail::CHECKSUMS_3)) != 0) {
		auto without = superblock;
		without.checksum = 0;
		if (detail::crc_with(0xFFFFFFFF, without) != superblock.checksum) {
			return State::UNKNOWN;
		}
	}
	start_ = superblock.start;
	length_ = superblock.blocks;
	first_ = superblock.first;
	sequence_ = superblock.sequence;
	seed_ = checksums::crc32c(0xFFFFFFFF, std::as_bytes(std::span{superblock.uuid}));
	is_wide_ = layout_.descriptor_size >= sizeof(GroupDescriptor);
	runs_.clear();
	for (std::uint32_t block = 0; block < length_;) {
		if (!reader.run_at(node, block, run) || run.is_zeros) {
			return start_ == 0 ? State::EMPTY : State::UNKNOWN;	// (and it can't be written)
		}
		run.length = std::min(run.length, length_ - block);
		runs_.push_back(run);
		block += run.length;
	}
	const bool is_known = (superblock.incompatible & ~detail::KNOWN) == 0 && superblock.read_only_compatible == 0;
	if (start_ != 0) {
		is_to_replay_ = is_known && start_ >= first_ && start_ < length_;
		return is_to_replay_ ? State::TO_REPLAY : State::UNKNOWN;
	}
	can_be_written_ = is_known && superblock.error == 0 && capacity() != 0;
	return State::EMPTY;
}

std::uint64_t Journal::place_of(std::uint32_t block) const
{
	for (const auto &run : runs_) {
		if (block < run.length) {
			return run.start + block;
		}
		block -= run.length;
	}
	return 0;	// (never: begin() keeps to capacity())
}

std::uint32_t Journal::blocks_per_descriptor() const
{
	const std::uint32_t tail = has_checksums() ? sizeof(std::uint32_t) : 0;
	return (layout_.block_size - static_cast<std::uint32_t>(sizeof(detail::JournalHeader)) - tail - detail::UUID_SIZE)
		/ detail::tag_size(has_checksums(), is_wide_);
}

std::uint32_t Journal::capacity() const
{
	const std::uint32_t room = length_ - first_;
	const std::uint32_t descriptors = room / (blocks_per_descriptor() + 1) + 1;
	return room > descriptors + 1 ? room - descriptors - 1 : 0;
}

bool Journal::write_superblock(const std::uint32_t start)
{
	const std::span bytes{superblock_.get(), layout_.block_size};
	auto &superblock = *view_of<detail::JournalSuperblock>(bytes);
	superblock.start = start;
	superblock.sequence = sequence_;
	std::uint32_t incompatible = superblock.incompatible & ~(detail::CHECKSUMS_2 | detail::CHECKSUMS_3 | detail::WIDE_NUMBERS);
	incompatible |= is_wide_ ? detail::WIDE_NUMBERS : 0;
	incompatible |= has_checksums() ? detail::CHECKSUMS_3 : 0;
	superblock.incompatible = incompatible;
	superblock.compatible = superblock.compatible & ~detail::OLD_CHECKSUMS;
	superblock.checksum_kind = has_checksums() ? detail::CRC32C : 0;
	superblock.checksum = 0;
	if (has_checksums()) {
		superblock.checksum = detail::crc_with(0xFFFFFFFF, superblock);
	}
	return blocks_.write(place_of(0), bytes);
}

void Journal::put_tag(const std::span<std::byte> descriptor, const std::uint32_t at, const std::uint64_t number,
	const std::uint32_t flags, const std::span<const std::byte> logged) const
{
	const auto low = static_cast<std::uint32_t>(number);
	const auto high = static_cast<std::uint32_t>(number >> 32);
	if (!has_checksums()) {
		const detail::Tag tag{low, std::uint16_t{0}, static_cast<std::uint16_t>(flags), high};
		put_record(descriptor.subspan(at, detail::tag_size(false, is_wide_)), tag);
		return;
	}
	const auto checksum = checksums::crc32c(detail::crc_with(seed_, detail::Big32{sequence_}), logged);
	put_record(descriptor.subspan(at), detail::Tag3{low, flags, high, checksum});
}

bool Journal::begin(const ChangedBlocks &changed)
{
	const Block descriptor{new (std::nothrow) std::byte[layout_.block_size]};
	const Block escaped{new (std::nothrow) std::byte[layout_.block_size]};
	if (descriptor == nullptr || escaped == nullptr || changed.empty() || changed.size() > capacity()) {
		return false;
	}
	const std::span descriptor_bytes{descriptor.get(), layout_.block_size};
	const std::span escaped_bytes{escaped.get(), layout_.block_size};
	const auto begins_as_ours = [](const std::span<const std::byte> block) {
		return *view_of<detail::Big32>(block) == detail::JOURNAL_MAGIC;
	};
	const auto escape = [&](const std::span<const std::byte> block) {
		std::memcpy(escaped.get(), block.data(), block.size());
		put_record(escaped_bytes, std::uint32_t{0});
		return std::span<const std::byte>{escaped_bytes};
	};
	Gathering log{blocks_, layout_.block_size};
	auto at = first_;
	auto left = static_cast<std::uint32_t>(changed.size());
	for (auto next = changed.begin(); left != 0;) {
		const auto count = std::min(left, blocks_per_descriptor());
		std::memset(descriptor.get(), 0, layout_.block_size);
		put_record(descriptor_bytes, detail::JournalHeader{detail::JOURNAL_MAGIC,
			static_cast<std::uint32_t>(detail::JournalBlock::DESCRIPTOR), sequence_});
		std::uint32_t tag_at = sizeof(detail::JournalHeader);
		auto described = next;
		for (std::uint32_t i = 0; i < count; ++i, ++described) {
			const std::span<const std::byte> block{described->second.get(), layout_.block_size};
			const bool is_escaped = begins_as_ours(block);
			const std::uint32_t flags = (is_escaped ? detail::ESCAPED : 0) | (i != 0 ? detail::SAME_UUID : 0)
				| (i + 1 == count ? detail::LAST : 0);
			put_tag(descriptor_bytes, tag_at, described->first, flags, is_escaped ? escape(block) : block);
			tag_at += detail::tag_size(has_checksums(), is_wide_);
			if (i == 0) {
				put_record(descriptor_bytes.subspan(tag_at),
					view_of<detail::JournalSuperblock>(std::span<const std::byte>{superblock_.get(), layout_.block_size})->uuid);
				tag_at += detail::UUID_SIZE;
			}
		}
		if (has_checksums()) {
			put_record(descriptor_bytes.last(sizeof(detail::Big32)),
				detail::Big32{checksums::crc32c(seed_, descriptor_bytes)});	// (over zeros in its place)
		}
		if (!log.add(place_of(at++), descriptor_bytes)) {
			return false;
		}
		for (std::uint32_t i = 0; i < count; ++i, ++next) {
			const std::span<const std::byte> block{next->second.get(), layout_.block_size};
			if (!log.add(place_of(at++), begins_as_ours(block) ? escape(block) : block)) {
				return false;
			}
		}
		left -= count;
	}
	end_ = at;
	return log.finish() && write_superblock(first_);
}

bool Journal::finish(const std::uint32_t now)
{
	const Block block{new (std::nothrow) std::byte[layout_.block_size]};
	if (block == nullptr) {
		return false;
	}
	const std::span bytes{block.get(), layout_.block_size};
	std::memset(block.get(), 0, layout_.block_size);
	detail::CommitBlock commit{};
	commit.header = {detail::JOURNAL_MAGIC, static_cast<std::uint32_t>(detail::JournalBlock::COMMIT), sequence_};
	commit.seconds = now;
	put_record(bytes, commit);
	if (has_checksums()) {
		commit.checksum[0] = checksums::crc32c(seed_, bytes);
		put_record(bytes, commit);
	}
	return blocks_.write(place_of(end_), bytes);
}

bool Journal::clear()
{
	++sequence_;
	if (write_superblock(0)) {
		return true;
	}
	--sequence_;
	return false;
}

} // namespace fs::ext4
