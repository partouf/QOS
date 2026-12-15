// A static Linux program's file, loaded at the addresses it asks for
#pragma once

#include <cstdint>
#include <expected>
#include <string_view>

namespace linux_layer::elf_file {

// What the program's start needs to know (initial_stack.h)
struct Image {
	std::uintptr_t entry;
	std::uintptr_t program_headers;	// where they are in memory, 0 if no segment holds them
	std::uint32_t program_header_count;
	std::uintptr_t end;		// behind its last segment (its brk starts there)
};

constexpr std::string_view NO_FILE = "no such file";

// Load path's segments into pages of their own (qos/runtime/pages.h), each
// with the protection it asks for; else why not
std::expected<Image, std::string_view> load(const char *path);

} // namespace linux_layer::elf_file
