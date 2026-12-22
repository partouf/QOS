#pragma once
// A partition to mount, as etc/mounts.conf and sbin/mount name it
// (mount_lines.cpp): the mount's name, then which partition by an id of
// its own, then perhaps "read-only":
//   backup guid 0FC63DAF-8483-4772-8E79-3D69D8477DE4
//   photos mbr 0x2C6709B7 2 read-only
//   scratch disk 1 partition 2
// Pure: standard headers and qos/config_reader.h (host-tested,
// tools/tests/mount_lines_test.cpp).
#include "qos/config_reader.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace fs::mount_lines {

// How the partition is named
enum class Finding : std::uint8_t {
	GPT_GUID = 0,		// the partition's unique GUID (not its type)
	MBR_SIGNATURE = 1,	// the disk signature of its MBR and the partition's number
	DISK_NUMBER = 2,	// the module ata's disk number and the partition's number
};

struct PartitionId {
	Finding finding = Finding::GPT_GUID;
	std::array<std::uint8_t, 16> guid{};	// GPT_GUID: as on disk (the first three groups little endian)
	std::uint32_t signature = 0;		// MBR_SIGNATURE
	std::uint32_t disk = 0;			// DISK_NUMBER
	std::uint32_t number = 0;		// MBR_SIGNATURE, DISK_NUMBER: ata::Partition::number

	friend bool operator==(const PartitionId &, const PartitionId &) = default;
};

struct Request {
	std::string_view point;
	PartitionId partition;
	bool is_read_only = false;
};

// Bytes of a mount's name (as fs's mount points: mounts::POINT_LIMIT)
constexpr std::uint32_t NAME_LIMIT = 15;

// Whether name can be a mount's name: 1 to NAME_LIMIT letters, digits,
// '-' and '_', and none of the names QOS's root and the per-program layers
// use (is_reserved)
bool is_good_name(std::string_view name);
// bin, sbin, mods, etc, lib, data, tmp, dev, proc, streams (in any case:
// FAT compares names without it)
bool is_reserved(std::string_view name);

// "0FC63DAF-8483-4772-8E79-3D69D8477DE4" (either case) as on disk;
// nothing if it is anything else
std::optional<std::array<std::uint8_t, 16>> guid_in(std::string_view text);

// The rest of line after the name: the partition's id and "read-only";
// what is wrong is noted on line (Reader::refuse)
std::optional<Request> partition_of(qos::config::Reader &line, std::string_view point);

// A whole line: the name first
std::optional<Request> request_of(qos::config::Reader &line);

// The id as it is written: "guid 0FC63DAF-...", "mbr 0x2C6709B7 2",
// "disk 1 partition 2"
std::string text_of(const PartitionId &partition);

} // namespace fs::mount_lines
