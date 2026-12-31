#pragma once
// Changing a disk's partition table: an MBR's four entries, or a GPT
// (both copies, with their CRC-32s, and the protective MBR). The table is
// loaded from the disk, changed in memory, checked, and turned into the
// sectors to write; the caller writes them (the module ata, through its
// cache) and reads the table again. Plain C++ (standard headers only): the
// module ata uses it, tools/tests builds it for the host. The formats:
// Docs/references/MbrAndGpt.md; the choices: Docs/Partitions.md.
//
//   partition_editor::Editor editor;
//   if (editor.load(reader) == Result::DONE && editor.add(partition, number) == Result::DONE) {
//       for (const auto &run : editor.runs()) { write run.bytes at run.first_sector }
//   }
//
// What it keeps: an MBR's boot code (bytes 0-0x1B7: QOS's own boot sector
// on its disk) and disk signature, logical partitions as they are (they
// can't be changed: an EBR chain isn't written), a GPT's entry size and
// count, its disk GUID, every byte of entries it doesn't change (names in
// UTF-16 included), a hybrid MBR. A GPT is always written whole: a damaged
// primary or backup is restored from the copy that was loaded.

#include "partition_table.h"

#include <cstdint>
#include <string_view>
#include <vector>

namespace qos::storage::partition_editor {

enum class Result : std::uint8_t {
	DONE,
	UNREADABLE,	// the table's sectors couldn't be read
	NO_TABLE,	// the disk has none to change: create one first
	NO_SUCH_PARTITION,
	OUT_OF_BOUNDS,	// past the disk or the usable area (an MBR: 2^32 sectors), or empty
	OVERLAPS,	// another partition's sectors
	NO_FREE_ENTRY,	// an MBR's four are used, or a GPT's array
	LOGICAL,	// a logical partition, or an extended one with logical ones in it
	BAD_TYPE,	// type 0, an extended or protective MBR type, a zero GUID
	BAD_NAME,	// longer than 36 characters, or not ASCII
	DISK_TOO_SMALL,	// for a GPT: its two copies and a block between
	NOT_WHOLE_BLOCKS,	// the disk's own blocks are larger than a sector
};

constexpr std::uint32_t GPT_ENTRIES = 128;	// in a new GPT
constexpr std::uint32_t GPT_ENTRY_SIZE = 128;
// GPT attribute bit 2: legacy BIOS bootable (what "active" sets on a GPT)
constexpr std::uint64_t GPT_LEGACY_BOOTABLE = 1u << 2;

struct NewPartition {
	std::uint64_t first_sector;
	std::uint64_t sectors;
	std::uint8_t type_guid[16];	// GPT, as on disk (mixed endian)
	std::uint8_t unique_guid[16];	// GPT: a new random one (mark_random_guid)
	std::uint8_t mbr_type;		// MBR
	bool is_active;			// MBR status 0x80 (the others' cleared); GPT attribute bit 2
	std::string_view name;		// GPT, ASCII, at most 36 characters
};

struct PartitionType {
	std::uint8_t guid[16];	// GPT
	std::uint8_t mbr_type;	// MBR
};

// Sectors to write: first_sector and on, bytes.size() / 512 of them
struct Run {
	std::uint64_t first_sector;
	std::vector<std::uint8_t> bytes;
};

// 16 random bytes made a version 4 (random) GUID, in GPT's byte order
void mark_random_guid(std::uint8_t (&guid)[16]);

class Editor {
public:
	// The table of reader's disk as it is (no table is fine: create one;
	// an MBR with four empty entries is one to add to, as QOS's own boot
	// sector is);
	// UNREADABLE if sector 0 or a valid GPT's sectors can't be read,
	// OUT_OF_BOUNDS if a GPT's entries lie past where its backup must go
	Result load(partition_table::SectorReader &reader);

	// An empty table instead of the one loaded: an MBR with signature (if
	// the disk had no MBR signature yet), or a GPT with disk_guid
	Result create_mbr(std::uint32_t signature);
	Result create_gpt(const std::uint8_t (&disk_guid)[16]);

	// Partitions by their number (partition_table::Partition::number)
	Result add(const NewPartition &partition, std::uint32_t &number);
	Result remove(std::uint32_t number);
	Result set_type(std::uint32_t number, const PartitionType &type);
	Result set_active(std::uint32_t number, bool is_active);

	partition_table::Scheme scheme() const { return scheme_; }
	// The partitions the table now describes (an MBR's logical ones
	// included), and as it was loaded
	std::vector<partition_table::Partition> partitions() const;
	const std::vector<partition_table::Partition> &loaded() const { return loaded_; }
	// The sectors to write for the table as it now is, in that order
	std::vector<Run> runs() const;
	// Whether writing the change leaves sectors first .. first + sectors - 1
	// alone: the partitions over them as they were (where and of which
	// type), and none of the table's own sectors among them but sector 0
	// (its boot code is kept)
	bool leaves_alone(std::uint64_t first, std::uint64_t sectors) const;

private:
	struct Range {
		std::uint64_t first;
		std::uint64_t sectors;
	};

	bool is_free(std::uint64_t first, std::uint64_t blocks, std::uint32_t except_number) const;
	std::uint8_t *mbr_entry(std::uint32_t number);
	const std::uint8_t *mbr_entry(std::uint32_t number) const;
	std::uint8_t *gpt_entry(std::uint32_t number);
	Result load_gpt(partition_table::SectorReader &reader);
	bool load_array(partition_table::SectorReader &reader, std::uint64_t header_lba);
	std::uint64_t gpt_array_blocks() const;
	std::uint64_t gpt_last_usable() const;
	std::vector<std::uint8_t> gpt_header(bool is_primary, std::uint32_t entries_crc) const;
	std::vector<Range> written() const;

	// The table as it counts itself, in the disk's own blocks
	std::vector<partition_table::Partition> own_partitions() const;

	std::uint32_t block_sectors_ = 1;
	std::uint64_t disk_blocks_ = 0;
	partition_table::Scheme loaded_scheme_ = partition_table::Scheme::NONE;
	partition_table::Scheme scheme_ = partition_table::Scheme::NONE;
	std::vector<partition_table::Partition> loaded_;
	std::uint8_t sector0_[partition_table::SECTOR_SIZE] = {};
	// MBR: its logical partitions, kept as they are
	std::vector<partition_table::Partition> logical_;	// (in blocks)
	// GPT (first_usable_, entries_lba_ and old_backup_header_ in blocks)
	std::uint8_t disk_guid_[16] = {};
	std::uint64_t first_usable_ = 0;
	std::uint64_t entries_lba_ = 0;	// the primary array's
	std::uint32_t entry_count_ = 0;
	std::uint32_t entry_size_ = 0;
	std::vector<std::uint8_t> entries_;
	// A GPT replaced by an MBR: its headers are cleared (sector 1 and this)
	std::uint64_t old_backup_header_ = 0;
	bool is_clearing_gpt_ = false;
};

} // namespace qos::storage::partition_editor
