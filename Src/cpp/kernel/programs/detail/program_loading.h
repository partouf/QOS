// Loading a program: checking its ELF header, its arguments on its stack,
// its segments read in and linked (program_loading.cpp)
#pragma once

#include "qos/kernel/elf.h"
#include "qos/kernel/linker.h"
#include "qos/kernel/program.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace qos::program::detail {

bool in_user_range(const std::uint64_t start, const std::uint64_t end);

// The end of the program's highest segment, a page's (0 if none); before
// load_into, which checks the segments
std::uintptr_t image_end(const elf::ProgramHeader *headers, std::uint32_t count);
bool valid_header(const elf::Header &header, const std::uint32_t size);
std::uint32_t execute_flags(const elf::ProgramHeader &segment);
std::uint64_t arguments_size(const std::string_view name, const std::span<const std::string_view> arguments,
	const std::uint32_t libraries);
void write_arguments(const std::string_view name, const std::span<const std::string_view> arguments,
	const std::uint32_t parent, const std::uint32_t clearance, const linker::Linked *linked, std::uintptr_t &stack_top);
bool load_into(const Files &files, const std::string_view path, const std::uint32_t size,
	const elf::ProgramHeader *headers, const elf::Header &header, const std::uintptr_t stack_end,
	linker::Linked *&linked, Failure &failure);

} // namespace qos::program::detail
