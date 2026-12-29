// What statfs tells a Linux program of a file system: Linux's magic
// number and name length for each of QOS's kinds (file_system_kinds.cpp;
// 64-bit only, as statfs in bin/linux)
#pragma once

#if defined(__x86_64__)

#include "files.h"

#include "qos/modules/fs.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace linux_layer::files::detail {

// Linux's magic numbers (linux/magic.h)
constexpr std::int64_t MSDOS_MAGIC = 0x4D44;
constexpr std::int64_t EXT4_MAGIC = 0xEF53;
constexpr std::int64_t TMPFS_MAGIC = 0x01021994;
constexpr std::int64_t PROC_MAGIC = 0x9FA0;
constexpr std::int64_t SOCKFS_MAGIC = 0x534F434B;
constexpr std::uint32_t QOS_NAME_LENGTH = 12;
constexpr std::uint32_t LONG_NAME_LENGTH = 255;

struct KindOf {
	std::int64_t type;
	std::string_view name;
	std::uint32_t name_length;
};

KindOf kind_of(const fs::VolumeKind kind);
std::int32_t describe_file_system(const std::string &place, FileSystemStatus &into);

} // namespace linux_layer::files::detail

#endif
