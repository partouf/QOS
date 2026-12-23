// One link: the program being loaded and its libraries (link.cpp; its
// symbols and relocations: relocate.cpp)
#pragma once

#include "places.h"
#include "search.h"

#include "qos/abi/arguments.h"
#include "qos/kernel/elf.h"
#include "qos/kernel/heap.h"
#include "qos/kernel/linker.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/program.h"
#include "qos/kernel/symbols.h"
#include "qos/memory.h"

#include <cstdint>
#include <span>
#include <string_view>
#include <type_traits>

namespace qos::linker::detail {

constexpr std::uint32_t MAX_RANGES = 8;	// PT_LOADs of one object
constexpr std::uint32_t MODULE_EXPORT = UINT32_MAX;	// resolve(): defined by a module, not an object
constexpr std::uintptr_t PAGE_MASK = paging::PAGE_SIZE - 1;

std::uintptr_t page_down(std::uintptr_t address);
std::uint64_t page_up(std::uint64_t address);
std::span<char> bytes_of(void *data, std::uint32_t size);
// name into unresolved, cut to its room
void name_failure(symbols::Unresolved &unresolved, std::string_view name);
// NO_EXECUTE unless the segment's flags have PF_X
std::uint32_t execute_flags(std::uint32_t segment_flags);

// Make a Linked for count libraries (on the heap, linker.cpp); nullptr if
// the heap is full
Linked *make_linked(std::uint32_t count);

// An array on the kernel heap that grows as items are added (by copying:
// plain items only); freed with it
template <typename Item>
class HeapArray {
	static_assert(std::is_trivially_copyable_v<Item>);

public:
	HeapArray() = default;
	~HeapArray() { heap::free(items_); }
	HeapArray(const HeapArray &) = delete;
	HeapArray &operator=(const HeapArray &) = delete;

	// Room for one more item (so that push() can't fail); false if the
	// heap is full
	bool has_room()
	{
		if (count_ < room_) {
			return true;
		}
		const std::uint64_t room = room_ == 0 ? 8 : std::uint64_t{room_} * 2;
		if (room * sizeof(Item) > UINT32_MAX) {
			return false;
		}
		auto *const bigger = static_cast<Item *>(heap::allocate(static_cast<std::uint32_t>(room * sizeof(Item))));
		if (bigger == nullptr) {
			return false;
		}
		if (items_ != nullptr) {
			memcpy(bigger, items_, count_ * sizeof(Item));
		}
		heap::free(items_);
		items_ = bigger;
		room_ = static_cast<std::uint32_t>(room);
		return true;
	}

	bool push(const Item &item)
	{
		if (!has_room()) {
			return false;
		}
		items_[count_++] = item;
		return true;
	}

	Item &operator[](const std::uint32_t index) { return items_[index]; }
	const Item &operator[](const std::uint32_t index) const { return items_[index]; }
	std::uint32_t size() const { return count_; }

private:
	Item *items_ = nullptr;
	std::uint32_t count_ = 0;
	std::uint32_t room_ = 0;
};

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
	Place *place;	// libraries: the place it is loaded from
	std::string_view name;	// libraries: the DT_NEEDED name it was first loaded for
	Range ranges[MAX_RANGES];
	std::uint32_t range_count;
	Range relro;
	// its tables: offsets from base (a library), or addresses (the program,
	// base 0: in the 64-bit image bin/linux is far above 4GB)
	std::uintptr_t symtab, strtab, hash, rel, jmprel, init_array, fini_array;
	std::uint32_t strsz, symbol_count, rel_size, jmprel_size, init_size, fini_size;
	std::uintptr_t dynamic;	// its PT_DYNAMIC's entries (a program address), dynamic_count of them
	std::uint32_t dynamic_count;
	bool is_listed;	// in Linked already
	bool is_new;	// its snapshot is made by this link
};

// A place this link claimed: to give back if it fails
struct Claimed {
	Place *place;
	bool is_made;
};

// objects_[from] needs objects_[to] (the order of the constructors)
struct Needs {
	std::uint32_t from;
	std::uint32_t to;
};

// The working state of one link (on the stack of link(): links share only
// the places)
class Link {
public:
	Link(const program::Files &files, const std::string_view path, program::Failure &failure)
		: files_{files}, failure_{failure}, search_{files, path}
	{
	}

	bool run(const elf::ProgramHeader *headers, std::uint32_t count, Linked *&linked);

private:
	bool inside(const Object &object, std::uint64_t address, std::uint64_t length) const;
	bool may_write(std::uint32_t index, std::uint64_t address, std::uint64_t length) const;
	std::string_view name_at(const Object &object, std::uint32_t offset) const;
	const elf::Symbol &symbol_at(const Object &object, std::uint32_t index) const;
	const elf::Symbol *find(const Object &object, std::string_view name, bool canonical) const;
	bool resolve(std::uint32_t from, std::string_view name, bool skip_program, std::uintptr_t &address,
		std::uint32_t &defined_in) const;
	bool parse_dynamic(Object &object, const elf::ProgramHeader &dynamic, bool is_library);
	bool next_needed(const Object &object, std::uint32_t &entry, std::string_view &name) const;
	std::uint32_t index_named(std::string_view name) const;
	bool add_program(const elf::ProgramHeader *headers, std::uint32_t count, const elf::ProgramHeader *&dynamic);
	bool add_segments(Object &object, const Place &place, const elf::ProgramHeader *&dynamic);
	bool map_from_snapshot(Place &place);
	bool map_from_file(std::string_view path, Place &place);
	bool read_headers(std::string_view path, Place &place);
	bool load_library(std::string_view path, std::string_view name, std::uint32_t &index);
	bool load_needed_by(std::uint32_t index);
	bool load_needed();
	bool relocate_table(std::uint32_t index, std::uintptr_t table, std::uint32_t size);
	bool relocate_all();
	void share_snapshots();
	void list_in_order(std::uint32_t index, Linked &linked);
	void give_back();

	const program::Files &files_;
	program::Failure &failure_;
	Search search_;
	HeapArray<Object> objects_;	// the program, then its libraries in load order
	HeapArray<Claimed> claimed_;
	HeapArray<Needs> needs_;
};

} // namespace qos::linker::detail
