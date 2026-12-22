#pragma once
// fdisk's partition types: names for the common ones (fat32, linux, efi,
// ...), each with its MBR type byte and GPT type GUID where it has one,
// and raw types (a hex byte for MBR, a GUID for GPT)
#include "qos/runtime/stream.h"

#include <cstdint>
#include <optional>
#include <string_view>

namespace fdisk::partition_types {

struct Type {
	std::uint8_t mbr_type;		// 0: none on MBR
	std::uint8_t guid[16];		// all zero: none on GPT; as on disk
};

// A type by name, "0x0C"/"0c" (MBR) or a GUID (GPT); nullopt if neither
std::optional<Type> parse(std::string_view text);

// The name of an MBR type or a GPT type GUID ("" if it has none)
std::string_view mbr_name(std::uint8_t type);
std::string_view gpt_name(const std::uint8_t (&guid)[16]);

// The names, for the usage text: "fat32 linux ..."
void print_names(qos::runtime::stream::Stream &stream);

} // namespace fdisk::partition_types
