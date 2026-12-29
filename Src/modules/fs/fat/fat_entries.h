#pragma once

// What FAT16 and FAT32 share in the module fs (fat16.h, fat32.h): the
// 32-byte directory entries, long names (VFAT), 8.3 names, and how a
// directory's slots become the entries fs shows. Where the slots are (a
// FAT16 root's fixed area, a chain of clusters) and how clusters are
// chained differ, and stay in fat16.cpp and fat32.cpp.

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace fs::fat {

constexpr std::uint32_t SECTOR_SIZE = 512;	// the only sector size taken
constexpr std::uint32_t FIRST_CLUSTER = 2;	// the first data cluster

// A directory is named by its first cluster; ROOT is the root directory
// (as ".." of a directory in the root says: cluster 0). FAT32 keeps its
// root in a cluster chain too, but it is named ROOT all the same.
constexpr std::uint32_t ROOT = 0;

// A directory entry (32 bytes, aligned as it is)
struct DirEntry {
	char name[11];			// DIR_Name: 8 + 3, upper case, padded with spaces
	std::uint8_t attributes;	// DIR_Attr
	std::uint8_t case_flags;	// DIR_NTRes: LOWER_CASE_NAME, LOWER_CASE_EXTENSION
	std::uint8_t created_tenths;	// DIR_CrtTimeTenth
	std::uint16_t created_time;	// DIR_CrtTime
	std::uint16_t created_date;	// DIR_CrtDate
	std::uint16_t accessed_date;	// DIR_LstAccDate
	std::uint16_t first_cluster_high;	// DIR_FstClusHI: FAT32 only (0 on FAT16)
	std::uint16_t written_time;	// DIR_WrtTime: hours 15-11, minutes 10-5, seconds / 2 4-0
	std::uint16_t written_date;	// DIR_WrtDate: year - 1980 15-9, month 8-5, day 4-0
	std::uint16_t first_cluster;	// DIR_FstClusLO: 0 for an empty file
	std::uint32_t size;		// DIR_FileSize: 0 for a directory
};
static_assert(sizeof(DirEntry) == 32);
static_assert(offsetof(DirEntry, attributes) == 11);
static_assert(offsetof(DirEntry, first_cluster_high) == 20);
static_assert(offsetof(DirEntry, written_date) == 24);
static_assert(offsetof(DirEntry, first_cluster) == 26);
static_assert(offsetof(DirEntry, size) == 28);

constexpr std::uint32_t ENTRIES_PER_SECTOR = SECTOR_SIZE / sizeof(DirEntry);
constexpr std::uint16_t EARLIEST_DATE = (1 << 5) | 1;	// 1980-01-01: month 1, day 1

// FAT's dates and times are local time; QOS has no time zone, so they are
// UTC here (as Linux mounts FAT with tz=UTC). A time to the 2 seconds, from
// 1980 to 2107.
struct Stamp {
	std::uint16_t date;	// year - 1980 15-9, month 8-5, day 4-0
	std::uint16_t time;	// hours 15-11, minutes 10-5, seconds / 2 4-0
};

// seconds since 1970 (UTC) as FAT's; before 1980 (or 0: no time known)
// the earliest, 1980-01-01 0:00
Stamp stamp_of(std::uint32_t utc_seconds);

// FAT's date and time as seconds since 1970; 0 for a date that isn't one
// (0: an entry written without one)
std::uint32_t seconds_of(std::uint16_t date, std::uint16_t time);

// The entry made now: created, written and accessed at the current time
// (uptime::utc_seconds)
void stamp_made(DirEntry &entry);

// The entry's file was written now (its size or contents): written and accessed
void stamp_written(DirEntry &entry);

// DirEntry::attributes
constexpr std::uint8_t ATTR_READ_ONLY = 0x01;
constexpr std::uint8_t ATTR_HIDDEN = 0x02;
constexpr std::uint8_t ATTR_SYSTEM = 0x04;
constexpr std::uint8_t ATTR_VOLUME_ID = 0x08;
constexpr std::uint8_t ATTR_DIRECTORY = 0x10;
constexpr std::uint8_t ATTR_ARCHIVE = 0x20;
constexpr std::uint8_t ATTR_LONG_NAME = 0x0F;	// all of the first four: a LongNameEntry
constexpr std::uint8_t ATTR_LONG_NAME_MASK = 0x3F;

// DirEntry::case_flags (Windows NT, Linux, mtools)
constexpr std::uint8_t LOWER_CASE_NAME = 0x08;
constexpr std::uint8_t LOWER_CASE_EXTENSION = 0x10;

// DirEntry::name[0]
constexpr char NAME_END = 0x00;		// free, and every entry after it too
constexpr char NAME_DELETED = static_cast<char>(0xE5);
constexpr char NAME_KANJI_E5 = 0x05;	// stands for a first character 0xE5
constexpr char NAME_DOT = '.';		// "." and ".."

// A part of a long name (VFAT): DIR_Attr = ATTR_LONG_NAME, just before the
// DirEntry it belongs to, the last part first. 13 UCS-2 characters, after
// the last one 0x0000 and then 0xFFFF.
// The characters are UCS-2, little endian, kept as bytes: name1 isn't
// aligned.
struct LongNameEntry {
	std::uint8_t order;		// LDIR_Ord: part 1-20 (bits 0-4), LONG_NAME_LAST
	std::uint8_t name1[10];		// LDIR_Name1: characters 1-5
	std::uint8_t attributes;	// LDIR_Attr: ATTR_LONG_NAME
	std::uint8_t type;		// LDIR_Type: 0
	std::uint8_t checksum;		// LDIR_Chksum: short_name_checksum of the DirEntry's name
	std::uint8_t name2[12];		// LDIR_Name2: characters 6-11
	std::uint16_t first_cluster;	// LDIR_FstClusLO: 0
	std::uint8_t name3[4];		// LDIR_Name3: characters 12-13
};
static_assert(sizeof(LongNameEntry) == 32);
static_assert(offsetof(LongNameEntry, attributes) == 11);
static_assert(offsetof(LongNameEntry, checksum) == 13);
static_assert(offsetof(LongNameEntry, name2) == 14);
static_assert(offsetof(LongNameEntry, name3) == 28);

constexpr std::uint8_t LONG_NAME_LAST = 0x40;
constexpr std::uint8_t LONG_NAME_ORDER_MASK = 0x1F;
constexpr std::uint32_t LONG_NAME_CHARACTERS = 13;	// per entry
constexpr std::uint32_t LONG_NAME_MAX = 255;
constexpr std::uint32_t LONG_NAME_PARTS = 20;	// 20 * 13 covers 255

// The checksum a long name's parts carry: over the 11 bytes of the short
// name (DirEntry::name)
std::uint8_t short_name_checksum(const char *name);

// An entry as fs shows it: the 8.3 entry and its name, the long name if it
// has a valid one, else the 8.3 name as "name.ext" (lower case where
// DirEntry::case_flags say so). Characters beyond ASCII show as '?'.
struct Found {
	DirEntry entry;
	char name[LONG_NAME_MAX];
	std::uint32_t name_length;
	std::uint32_t cluster;		// the first: both halves on FAT32, the low one on FAT16
	std::uint32_t entry_sector;	// where entry is on the device (for a write)
	std::uint32_t entry_offset;	// in that sector
	// where the long name's parts are (for remove); 0 parts without one
	std::uint32_t part_count;
	std::uint32_t part_sectors[LONG_NAME_PARTS];
	std::uint16_t part_offsets[LONG_NAME_PARTS];

	std::string_view name_view() const { return std::string_view{name, name_length}; }
	bool is_directory() const { return (entry.attributes & ATTR_DIRECTORY) != 0; }
	std::uint32_t first_cluster() const { return cluster; }
};

// A long name being put together from its parts, the last part first
class LongName {
public:
	void reset() { expected_ = 0; }
	// One part; a part out of order starts over (or drops the name)
	void add(const LongNameEntry &part);
	// The name, if the parts were complete and belong to entry
	bool take(const DirEntry &entry, Found &found);

private:
	char text_[LONG_NAME_MAX];
	std::uint32_t length_ = 0;
	std::uint32_t expected_ = 0;	// the order of the next part; 0: none expected
	std::uint8_t checksum_ = 0;
	bool complete_ = false;
};

// Turns a directory's slots, in order, into the entries fs shows: deleted
// slots, the volume label, "." and ".." are skipped, long name parts
// gathered for the entry after them
class EntryCollector {
public:
	// has_high_cluster: FAT32 (DIR_FstClusHI is the cluster's high half; on
	// FAT16 that field may hold something else, OS/2's extended attributes)
	explicit EntryCollector(const bool has_high_cluster) : has_high_cluster_{has_high_cluster} {}

	// The slot at sector, offset; true (and found filled) if it completes
	// an entry fs shows
	bool take(const DirEntry &slot, std::uint32_t sector, std::uint32_t offset, Found &found);

private:
	bool has_high_cluster_;
	LongName long_name_;
	std::uint32_t part_sectors_[LONG_NAME_PARTS];
	std::uint16_t part_offsets_[LONG_NAME_PARTS];
	std::uint32_t part_count_ = 0;
};

// Looks for one name among a directory's slots, in order, as
// EntryCollector shows entries and is_named matches them, but without
// putting together the names that can't be it: a long name's part read
// first (its last) gives its length, then each part is compared with that
// piece of the name as it comes; at the first difference the rest of the
// entry is passed over (its slots still looked at, a byte or two each: an
// entry broken by an earlier fault mustn't take its neighbours along).
class NameMatcher {
public:
	enum class Result : std::uint8_t {
		NOT_YET,	// not this slot (go on)
		FOUND,		// found filled
		// the entry's 8.3 name is the one looked for, and it has a long
		// name, which wasn't kept: put it together (EntryCollector)
		BY_ALIAS,
	};

	// name: what is looked for (a path's part, compared ignoring case);
	// has_high_cluster as EntryCollector's
	NameMatcher(std::string_view name, bool has_high_cluster);

	// The slot at sector, offset (not the end mark)
	Result take(const DirEntry &slot, std::uint32_t sector, std::uint32_t offset, Found &found);

private:
	void start(const LongNameEntry &part);
	void compare(const LongNameEntry &part);
	void reset();

	std::string_view name_;
	bool has_high_cluster_;
	bool may_be_short_;		// name can be an 8.3 name ("name.ext", 12 at most)
	// the long name before the slot to come
	std::uint32_t expected_ = 0;	// the next part's order; 0: none expected
	std::uint8_t checksum_ = 0;
	bool has_long_name_ = false;	// a valid long name is being read (matching or not)
	bool is_matching_ = false;	// and every part so far is name's
	char text_[LONG_NAME_MAX];	// what matched, as on the disk
	std::uint32_t part_count_ = 0;
	std::uint32_t part_sectors_[LONG_NAME_PARTS];
	std::uint16_t part_offsets_[LONG_NAME_PARTS];
};

// The 8.3 name as "name.ext" into found (no dot without an extension)
void put_short_name(const DirEntry &entry, Found &found);

// Whether found is called part, by its long or its 8.3 name, without
// regard to case
bool is_named(const Found &found, std::string_view part);

// QOS's executable mark (Docs/Fat32.md, "Executable files"). INTENTIONALLY
// OFF-SPEC: FAT has no such flag, so QOS keeps it in the short name: the
// first two characters of its extension are QX. The specification has the
// short name (the alias of a long name) derived from the long name; QOS
// writes an alias of its own choosing, which still is a valid 8.3 name,
// and the long name's parts carry its checksum as they must, so fsck.fat,
// chkdsk, Windows and Linux accept it (they show the long name and ignore
// what the alias says). They make a new alias when they rename or copy a
// file, so the mark goes then, as +x does on FAT under Linux. The
// extension's third character is the executable's owning clearance: an ASCII
// digit ("QX2": clearance 2); anything else (' ', what QOS writes when it marks
// a file) the default, CLEARANCE_DEFAULT.
constexpr char EXECUTABLE_EXTENSION[2] = {'Q', 'X'};
bool is_executable(const DirEntry &entry);

// FAT keeps no owning clearance (Docs/FileSys.txt): every file and directory is
// in CLEARANCE_DEFAULT, the lowest, but an executable whose alias's extension
// has a digit as its third character is in that clearance (intentionally
// off-spec, as the mark)
constexpr std::uint32_t CLEARANCE_DEFAULT = 9;
// A module (ATTR_SYSTEM: fs's module flag, which only clearances 0 and 1 may
// set) is with clearance 1, as the build gives modules on QOS's own volume:
// QKernel loads modules of clearances 0 and 1 only
constexpr std::uint32_t CLEARANCE_MODULES = 1;
std::uint32_t clearance_of(const DirEntry &entry);

// A FAT file with the attribute SYSTEM is a module (fs::MODULE), as the QOS
// format's ATTR_MODULE: a ring 0 module QKernel may load
bool is_module(const DirEntry &entry);

// Whether name is a long name QOS writes: 1-255 characters of printable
// ASCII, none of " * / : < > ? \ |, not "." or "..", not ending in a dot
// or a space
bool is_valid_long_name(std::string_view name);
// How many LongNameEntry parts name takes (13 characters each)
std::uint32_t long_name_part_count(std::string_view name);
// Part number (1 = the name's first 13 characters) of count, for the
// short name whose short_name_checksum is checksum
LongNameEntry long_name_part(std::string_view name, std::uint32_t number, std::uint32_t count, std::uint8_t checksum);
// An 8.3 name as an entry holds it (comparable, sortable)
using ShortName = std::array<char, 11>;

// The alias of the long name name with numeric tail number: up to 6
// characters of it upper case ("~number" after them, 8 in all), what
// isn't allowed in an 8.3 name as '_', spaces and dots dropped; the
// extension the first 3 after its last dot (never starting with the mark:
// QX becomes Q_), or with executable EXECUTABLE_EXTENSION and third as
// its third character (intentionally off-spec: see EXECUTABLE_EXTENSION)
void make_alias(std::string_view name, std::uint32_t number, bool executable, char third, char (&out)[11]);

// The 8.3 entry name for name, and its case flags; false if name doesn't
// fit 8.3: 1-8 characters, at most one dot and 0-3 after it, the
// characters FAT allows, each part in one case ("new.txt", "NEW.TXT",
// "new.TXT"; not "New.txt": that needs a long name)
bool make_short_name(std::string_view name, char (&out)[11], std::uint8_t &case_flags);

// "a/b/c" -> "a/b" and "c"; "c" -> "" and "c"
void split_path(std::string_view path, std::string_view &parent, std::string_view &name);

// The entry of a new directory whose first cluster is cluster (its name is
// set where it is placed): ATTR_DIRECTORY, size 0, the earliest date
DirEntry new_directory_entry(std::uint32_t cluster);

// The first sector of a new directory's first cluster: "." (the directory
// itself, cluster) and ".." (its parent: parent's first cluster, ROOT for
// the root), the rest zeros (the end mark)
void new_directory_start(std::uint32_t cluster, std::uint32_t parent, std::uint8_t (&sector)[SECTOR_SIZE]);

} // namespace fs::fat
