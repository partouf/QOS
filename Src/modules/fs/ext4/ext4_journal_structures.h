#pragma once
// The structures of an ext4 volume's journal (jbd2's), for ext4_journal.cpp
// and ext4_replay.cpp
#include "ext4/ext4_checksums.h"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>

namespace fs::ext4::detail {

// Everything in the journal is big-endian
template <typename T>
class Big {
public:
	constexpr Big() = default;
	constexpr Big(const T value) : value_{std::byteswap(value)} {}
	constexpr operator T() const { return std::byteswap(value_); }

private:
	T value_ = 0;
};
using Big16 = Big<std::uint16_t>;
using Big32 = Big<std::uint32_t>;

constexpr std::uint32_t JOURNAL_MAGIC = 0xC03B3998;

enum class JournalBlock : std::uint32_t {
	DESCRIPTOR = 1,
	COMMIT = 2,
	REVOKED = 5,
	SUPERBLOCK = 4,		// (3: an older one, without features)
};

struct JournalHeader {
	Big32 magic;
	Big32 kind;
	Big32 sequence;
};

// JournalSuperblock::incompatible
constexpr std::uint32_t REVOKED = 0x1;
constexpr std::uint32_t WIDE_NUMBERS = 0x2;
constexpr std::uint32_t CHECKSUMS_2 = 0x8;
constexpr std::uint32_t CHECKSUMS_3 = 0x10;
constexpr std::uint32_t KNOWN = REVOKED | WIDE_NUMBERS | CHECKSUMS_2 | CHECKSUMS_3;
constexpr std::uint32_t OLD_CHECKSUMS = 0x1;	// JournalSuperblock::compatible

constexpr std::uint8_t CRC32C = 4;

struct JournalSuperblock {
	JournalHeader header;
	Big32 block_size;
	Big32 blocks;
	Big32 first;
	Big32 sequence;
	Big32 start;		// 0: empty
	Big32 error;
	Big32 compatible;
	Big32 incompatible;
	Big32 read_only_compatible;
	std::uint8_t uuid[16];
	Big32 users;
	Big32 copy;
	Big32 most_blocks;
	Big32 most_data;
	std::uint8_t checksum_kind;
	std::uint8_t unused_51[0xFC - 0x51];
	Big32 checksum;
	std::uint8_t all_users[768];
};
static_assert(sizeof(JournalSuperblock) == 1024 && offsetof(JournalSuperblock, uuid) == 0x30
	&& offsetof(JournalSuperblock, checksum_kind) == 0x50 && offsetof(JournalSuperblock, checksum) == 0xFC);

// In a descriptor block after its header, one for each block that follows;
// after the first the journal's UUID
struct Tag {
	Big32 low;
	Big16 checksum;
	Big16 flags;
	Big32 high;	// with WIDE_NUMBERS
};
struct Tag3 {		// with CHECKSUMS_3
	Big32 low;
	Big32 flags;
	Big32 high;
	Big32 checksum;
};
static_assert(sizeof(Tag) == 12 && sizeof(Tag3) == 16);
constexpr std::uint32_t UUID_SIZE = 16;

constexpr std::uint32_t ESCAPED = 1;	// the block began with JOURNAL_MAGIC, zeros here
constexpr std::uint32_t SAME_UUID = 2;	// none after this tag
constexpr std::uint32_t LAST = 8;

struct CommitBlock {
	JournalHeader header;
	std::uint8_t checksum_kind;
	std::uint8_t checksum_size;
	std::uint8_t unused[2];
	Big32 checksum[8];
	Big32 seconds_high;
	Big32 seconds;
	Big32 nanoseconds;
};
static_assert(offsetof(CommitBlock, checksum) == 0x10 && offsetof(CommitBlock, seconds_high) == 0x30);

// A block of numbers that must not be put in place from this or an earlier
// transaction: after this 8 or 4 bytes each
struct RevokedHeader {
	JournalHeader header;
	Big32 bytes;	// used in the block, this included
};
static_assert(sizeof(RevokedHeader) == 16);

template <typename T>
std::uint32_t crc_with(const std::uint32_t crc, const T &value)
{
	return checksums::crc32c(crc, std::as_bytes(std::span{&value, 1}));
}

} // namespace fs::ext4::detail
