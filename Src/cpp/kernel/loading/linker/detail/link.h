// One link: the program being loaded and its libraries (link.cpp; its
// symbols and relocations: relocate.cpp)
#pragma once

#include "places.h"

#include "qos/abi/arguments.h"
#include "qos/kernel/elf.h"
#include "qos/kernel/linker.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/program.h"
#include "qos/kernel/symbols.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace qos::linker::detail {

constexpr std::uint32_t MAX_OBJECTS = 1 + arguments::MAX_LIBRARIES;	// the program and its libraries
constexpr std::uint32_t MAX_NEEDED = 16;	// DT_NEEDED names of one object
constexpr std::uint32_t MAX_RANGES = 8;	// PT_LOADs of one object
constexpr std::uintptr_t PAGE_MASK = paging::PAGE_SIZE - 1;

std::uintptr_t page_down(std::uintptr_t address);
std::uint64_t page_up(std::uint64_t address);
std::span<char> bytes_of(void *data, std::uint32_t size);
// name into unresolved, cut to its room
void name_failure(symbols::Unresolved &unresolved, std::string_view name);
// NO_EXECUTE unless the segment's flags have PF_X
std::uint32_t execute_flags(std::uint32_t segment_flags);

// A loaded segment, in the program's addresses
struct Range {
	std::uintptr_t start;
	std::uintptr_t end;
	bool is_writable;
	bool is_executable;
};

// One object of the program: the program itself (objects_[0], base 0) or
// one of its libraries. Its table addresses are as in the file (base is
// added when they are used).
struct Object {
	std::uintptr_t base;
	std::uint32_t place;	// libraries: place_at(place)
	Range ranges[MAX_RANGES];
	std::uint32_t range_count;
	Range relro;
	// its tables: offsets from base (a library), or addresses (the program,
	// base 0: in the 64-bit image bin/linux is far above 4GB)
	std::uintptr_t symtab, strtab, hash, rel, jmprel, init_array, fini_array;
	std::uint32_t strsz, symbol_count, rel_size, jmprel_size, init_size, fini_size;
	std::uint32_t needed_names[MAX_NEEDED];	// DT_NEEDED: offsets in strtab
	std::uint32_t needed_name_count;
	std::uint8_t needed[MAX_NEEDED];	// the libraries among them: objects_[]
	std::uint32_t needed_count;
	bool is_listed;	// in Linked already
	bool is_new;	// its snapshot is made by this link
};

// A place this link claimed: to give back if it fails
struct Claimed {
	std::uint32_t place;
	bool is_made;
};

// The working state of one link (on the stack of link(): links share only
// the places)
class Link {
public:
	Link(const program::Files &files, program::Failure &failure) : files_{files}, failure_{failure} {}

	bool run(const elf::ProgramHeader *headers, std::uint32_t count, Linked &linked);

private:
	bool inside(const Object &object, std::uint64_t address, std::uint64_t length) const;
	bool may_write(std::uint32_t index, std::uint64_t address, std::uint64_t length) const;
	std::string_view name_at(const Object &object, std::uint32_t offset) const;
	const elf::Symbol &symbol_at(const Object &object, std::uint32_t index) const;
	const elf::Symbol *find(const Object &object, std::string_view name, bool canonical) const;
	bool resolve(std::uint32_t from, std::string_view name, bool skip_program, std::uintptr_t &address,
		std::uint32_t &defined_in) const;
	bool parse_dynamic(Object &object, const elf::ProgramHeader &dynamic, bool is_library);
	bool add_program(const elf::ProgramHeader *headers, std::uint32_t count, const elf::ProgramHeader *&dynamic);
	bool add_segments(Object &object, const Place &place, const elf::ProgramHeader *&dynamic);
	bool map_from_snapshot(std::uint32_t place);
	bool map_from_file(std::string_view path, std::uint32_t place);
	bool read_headers(std::string_view path, std::uint32_t place);
	bool load_library(std::string_view path, std::uint32_t &index);
	bool load_needed();
	bool relocate_table(std::uint32_t index, std::uintptr_t table, std::uint32_t size);
	bool relocate_all();
	void share_snapshots();
	void list_in_order(std::uint32_t index, Linked &linked);
	void give_back();

	const program::Files &files_;
	program::Failure &failure_;
	Object objects_[MAX_OBJECTS];
	std::uint32_t object_count_ = 0;
	Claimed claimed_[MAX_OBJECTS];
	std::uint32_t claimed_count_ = 0;
};

} // namespace qos::linker::detail
