// One link: the program being loaded and its libraries (see link.h)
#include "link.h"
#include "places.h"

#include "qos/kernel/heap.h"
#include "qos/kernel/paging.h"
#include "qos/memory.h"

#include <cstdint>
#include <span>
#include <string_view>

using namespace std::literals;

namespace qos::linker::detail {

std::uintptr_t page_down(const std::uintptr_t address)
{
	return address & ~PAGE_MASK;
}

std::uint64_t page_up(const std::uint64_t address)
{
	return (address + PAGE_MASK) & ~std::uint64_t{PAGE_MASK};
}

std::span<char> bytes_of(void *data, const std::uint32_t size)
{
	return std::span<char>{static_cast<char *>(data), size};
}

void name_failure(symbols::Unresolved &unresolved, const std::string_view name)
{
	unresolved.length = name.size() < sizeof(unresolved.name) ? name.size() : sizeof(unresolved.name);
	memcpy(unresolved.name, name.data(), unresolved.length);
}

std::uint32_t execute_flags(const std::uint32_t segment_flags)
{
	return (segment_flags & elf::PF_X) != 0 ? 0 : paging::NO_EXECUTE;
}

// Whether [address, address + length) (a program address) lies in one of
// the object's segments
bool Link::inside(const Object &object, const std::uint64_t address, const std::uint64_t length) const
{
	for (std::uint32_t i = 0; i < object.range_count; ++i) {
		const auto &range = object.ranges[i];
		if (address >= range.start && address + length <= range.end) {
			return true;
		}
	}
	return false;
}

// Whether a relocation may write [address, address + length): anywhere in
// the program (its GOT is in a read-only segment, made read-only
// afterwards), only in a library's writable segments (its others are
// shared)
bool Link::may_write(const std::uint32_t index, const std::uint64_t address, const std::uint64_t length) const
{
	const auto &object = objects_[index];
	for (std::uint32_t i = 0; i < object.range_count; ++i) {
		const auto &range = object.ranges[i];
		if ((index == 0 || range.is_writable) && address >= range.start && address + length <= range.end) {
			return true;
		}
	}
	return false;
}

// The object's PT_DYNAMIC: its tables and the names it needs
bool Link::parse_dynamic(Object &object, const elf::ProgramHeader &dynamic, const bool is_library)
{
	if (dynamic.memsz % sizeof(elf::Dynamic) != 0 || !inside(object, object.base + dynamic.vaddr, dynamic.memsz)) {
		return false;
	}
	std::uint32_t symbol_size = sizeof(elf::Symbol);
	std::uint32_t relocation_size = sizeof(elf::Relocation);
	std::uint32_t plt_type = elf::DT_RELOCATIONS;
	const auto *entries = reinterpret_cast<const elf::Dynamic *>(object.base + dynamic.vaddr);
	for (std::uint32_t i = 0; i < dynamic.memsz / sizeof(elf::Dynamic) && entries[i].tag != elf::DT_NULL; ++i) {
		const auto value = entries[i].value;
		switch (entries[i].tag) {
		case elf::DT_NEEDED:
			if (object.needed_name_count == MAX_NEEDED) {
				return false;
			}
			object.needed_names[object.needed_name_count++] = value;
			break;
		case elf::DT_HASH: object.hash = value; break;
		case elf::DT_SYMTAB: object.symtab = value; break;
		case elf::DT_SYMENT: symbol_size = value; break;
		case elf::DT_STRTAB: object.strtab = value; break;
		case elf::DT_STRSZ: object.strsz = value; break;
		case elf::DT_RELOCATIONS: object.rel = value; break;
		case elf::DT_RELOCATIONS_SIZE: object.rel_size = value; break;
		case elf::DT_RELOCATIONS_ENTRY: relocation_size = value; break;
		case elf::DT_JMPREL: object.jmprel = value; break;
		case elf::DT_PLTRELSZ: object.jmprel_size = value; break;
		case elf::DT_PLTREL: plt_type = value; break;
		case elf::DT_INIT_ARRAY: object.init_array = value; break;
		case elf::DT_INIT_ARRAYSZ: object.init_size = value; break;
		case elf::DT_FINI_ARRAY: object.fini_array = value; break;
		case elf::DT_FINI_ARRAYSZ: object.fini_size = value; break;
		case elf::DT_PREINIT_ARRAY:
			if (is_library) {
				return false;	// only a program may have one
			}
			break;
		case elf::DT_OTHER_RELOCATIONS:
		case elf::DT_TEXTREL:
		case elf::DT_INIT:	// code that would have to run: nothing runs it
		case elf::DT_FINI:
			return false;
		default:
			break;	// DT_SONAME, DT_FLAGS, DT_RELCOUNT, DT_PLTGOT, ...
		}
	}
	if (symbol_size != sizeof(elf::Symbol) || relocation_size != sizeof(elf::Relocation) || plt_type != elf::DT_RELOCATIONS
		|| (object.strtab != 0 && !inside(object, object.base + object.strtab, object.strsz))
		|| object.init_size % sizeof(std::uintptr_t) != 0 || object.fini_size % sizeof(std::uintptr_t) != 0
		|| (object.init_size != 0 && !inside(object, object.base + object.init_array, object.init_size))
		|| (object.fini_size != 0 && !inside(object, object.base + object.fini_array, object.fini_size))) {
		return false;
	}
	if (object.hash != 0) {
		// buckets and chains; the chain count is the symbol count
		if (!inside(object, object.base + object.hash, 8)) {
			return false;
		}
		const auto *table = reinterpret_cast<const std::uint32_t *>(object.base + object.hash);
		const std::uint64_t words = 2ull + table[0] + table[1];
		if (table[0] == 0 || !inside(object, object.base + object.hash, words * 4)
			|| !inside(object, object.base + object.symtab, std::uint64_t{table[1]} * sizeof(elf::Symbol))) {
			return false;
		}
		object.symbol_count = table[1];
	}
	// symbols are looked up through the hash table: a library must have one
	return !is_library || object.symbol_count != 0;
}

// The program's own segments and tables (objects_[0]); dynamic is nullptr
// if it has no PT_DYNAMIC
bool Link::add_program(const elf::ProgramHeader *headers, const std::uint32_t count, const elf::ProgramHeader *&dynamic)
{
	auto &object = objects_[0];
	object = Object{};
	dynamic = nullptr;
	for (std::uint32_t i = 0; i < count; ++i) {
		const auto &segment = headers[i];
		if (segment.type == elf::PT_DYNAMIC) {
			dynamic = &segment;
		}
		if (segment.type != elf::PT_LOAD || segment.memsz == 0) {
			continue;
		}
		if (object.range_count == MAX_RANGES) {
			return false;
		}
		object.ranges[object.range_count++] = Range{segment.vaddr, segment.vaddr + segment.memsz,
			(segment.flags & elf::PF_W) != 0, (segment.flags & elf::PF_X) != 0};
	}
	object_count_ = 1;
	return dynamic == nullptr || parse_dynamic(object, *dynamic, false);
}

// The object's segments (as its place's headers say), RELRO and PT_DYNAMIC
bool Link::add_segments(Object &object, const Place &place, const elf::ProgramHeader *&dynamic)
{
	dynamic = nullptr;
	for (std::uint32_t i = 0; i < place.header_count; ++i) {
		const auto &segment = place.headers[i];
		if (segment.type == elf::PT_DYNAMIC) {
			dynamic = &segment;
		}
		if (segment.type == elf::PT_GNU_RELRO) {
			object.relro = Range{object.base + segment.vaddr, object.base + segment.vaddr + segment.memsz, false, false};
		}
		if (segment.type != elf::PT_LOAD || segment.memsz == 0) {
			continue;
		}
		if (object.range_count == MAX_RANGES) {
			return false;
		}
		const auto start = object.base + segment.vaddr;
		object.ranges[object.range_count++] = Range{start, start + segment.memsz, (segment.flags & elf::PF_W) != 0,
			(segment.flags & elf::PF_X) != 0};
	}
	return dynamic != nullptr;
}

// Map a resident library from its snapshot: its read-only pages shared,
// its writable pages copies of the templates
bool Link::map_from_snapshot(const std::uint32_t place)
{
	const auto &resident = place_at(place);	// RESIDENT and held: nobody changes it
	for (std::uint32_t i = 0; i < resident.header_count; ++i) {
		const auto &segment = resident.headers[i];
		if (segment.type != elf::PT_LOAD || segment.memsz == 0) {
			continue;
		}
		const auto start = page_down(resident.base + segment.vaddr);
		const auto end = page_up(std::uint64_t{resident.base} + segment.vaddr + segment.memsz);
		for (std::uintptr_t page = start; page < end; page += paging::PAGE_SIZE) {
			const auto entry = snapshot_of(place, resident.base, page);
			if (entry == frames::Frame::NONE) {
				return false;
			}
			const bool mapped = (segment.flags & elf::PF_W) != 0
				? program::map_user_pages(page, page + paging::PAGE_SIZE, paging::NO_EXECUTE)
					&& copy_template(entry, page)
				: paging::map(page, entry, paging::USER | paging::SHARED | execute_flags(segment.flags));
			if (!mapped) {
				return false;
			}
		}
	}
	return true;
}

// Read a library from its file into the active space, keeping the
// templates of its writable pages in its (LOADING) place
bool Link::map_from_file(const std::string_view path, const std::uint32_t place)
{
	const auto &loading = place_at(place);
	for (std::uint32_t i = 0; i < loading.header_count; ++i) {
		const auto &segment = loading.headers[i];
		if (segment.type != elf::PT_LOAD || segment.memsz == 0) {
			continue;
		}
		const auto start = loading.base + segment.vaddr;
		const auto end = std::uint64_t{start} + segment.memsz;
		// writable until the relocations are done; executable only code
		if (!program::map_user_pages(page_down(start), page_up(end), execute_flags(segment.flags))) {
			return false;
		}
		if (segment.filesz != 0
			&& !files_.read(path, segment.offset, bytes_of(reinterpret_cast<void *>(start), segment.filesz))) {
			failure_.read_failed = true;
			return false;
		}
		if ((segment.flags & elf::PF_W) != 0) {
			for (std::uintptr_t page = page_down(start); page < page_up(end); page += paging::PAGE_SIZE) {
				if (!keep_template(snapshot_of(place, loading.base, page), page)) {
					return false;
				}
			}
		}
	}
	return true;
}

// Check a library's file and give its (LOADING) place its headers and
// address; false (failure says why, when it can) if it isn't a library QOS
// can load
bool Link::read_headers(const std::string_view path, const std::uint32_t place)
{
	std::uint32_t size;
	if (!files_.size(path, size)) {
		name_failure(failure_.library, path);
		return false;
	}
	elf::Header header;
	if (size < sizeof(header) || !files_.read(path, 0, bytes_of(&header, sizeof(header)))) {
		failure_.read_failed = true;
		return false;
	}
	if (!elf::check_header(header, size, elf::TYPE_DYN) || header.phnum > program::MAX_PROGRAM_HEADERS) {
		return false;
	}
	auto &loading = place_at(place);	// LOADING: this link's alone
	if (!files_.read(path, header.phoff, bytes_of(loading.headers, header.phnum * sizeof(elf::ProgramHeader)))) {
		failure_.read_failed = true;
		return false;
	}
	loading.header_count = header.phnum;
	// its extent; segments on pages of their own (their permissions
	// differ), none both writable and executable
	std::uint64_t extent = 0;
	for (std::uint32_t i = 0; i < header.phnum; ++i) {
		const auto &a = loading.headers[i];
		if (a.type == elf::PT_TLS) {
			return false;
		}
		if (a.type != elf::PT_LOAD || a.memsz == 0) {
			continue;
		}
		if (a.filesz > a.memsz || std::uint64_t{a.offset} + a.filesz > size
			|| ((a.flags & elf::PF_W) != 0 && (a.flags & elf::PF_X) != 0)) {
			return false;
		}
		for (std::uint32_t j = 0; j < i; ++j) {
			const auto &b = loading.headers[j];
			if (b.type == elf::PT_LOAD && b.memsz != 0 && page_down(a.vaddr) < page_up(std::uint64_t{b.vaddr} + b.memsz)
				&& page_down(b.vaddr) < page_up(std::uint64_t{a.vaddr} + a.memsz)) {
				return false;
			}
		}
		const auto end = page_up(std::uint64_t{a.vaddr} + a.memsz);
		extent = end > extent ? end : extent;
	}
	return extent != 0 && assign_address(place, extent) && has_snapshot_table(loading);
}

// Load the library at path into the active space as the next object: from
// its snapshot if programs use it, else from its file (making the snapshot)
bool Link::load_library(const std::string_view path, std::uint32_t &index)
{
	if (object_count_ == MAX_OBJECTS) {
		return false;
	}
	std::uint32_t place;
	const auto claim = claim_place(path, place);
	if (claim == Claim::FAILED) {
		return false;
	}
	claimed_[claimed_count_++] = Claimed{place, claim == Claim::MAKE};
	// a snapshot others made without checking it, for a load that checks
	// (it is RESIDENT and held: its flag doesn't change meanwhile)
	if (claim == Claim::RESIDENT && !place_at(place).is_checked && !files_.may_share_unchecked(path)) {
		return false;
	}
	auto &object = objects_[object_count_];
	object = Object{};
	object.is_new = claim == Claim::MAKE;
	if (object.is_new ? !read_headers(path, place) || !map_from_file(path, place) : !map_from_snapshot(place)) {
		return false;
	}
	object.base = place_at(place).base;
	object.place = place;
	const elf::ProgramHeader *dynamic;
	if (!add_segments(object, place_at(place), dynamic) || !parse_dynamic(object, *dynamic, true)) {
		return false;
	}
	index = object_count_++;
	return true;
}

// Load what every object needs, breadth first (the order symbols are
// looked up in); a library already loaded for this program is used again
bool Link::load_needed()
{
	for (std::uint32_t i = 0; i < object_count_; ++i) {
		for (std::uint32_t k = 0; k < objects_[i].needed_name_count; ++k) {
			const auto name = name_at(objects_[i], objects_[i].needed_names[k]);
			if (name.empty()) {
				return false;
			}
			if (name.find(".so"sv) == std::string_view::npos) {
				continue;	// a module's import library: its exports are bound by name
			}
			// lib/NAME, on the heap for as long as this needs it
			const auto length = static_cast<std::uint32_t>(LIBRARY_DIRECTORY.size() + name.size());
			auto *const path = static_cast<char *>(heap::allocate(length));
			if (path == nullptr) {
				name_failure(failure_.library, name);
				return false;
			}
			memcpy(path, LIBRARY_DIRECTORY.data(), LIBRARY_DIRECTORY.size());
			memcpy(path + LIBRARY_DIRECTORY.size(), name.data(), name.size());
			const std::string_view path_view{path, length};
			std::uint32_t found = 0;
			for (std::uint32_t j = 1; j < object_count_ && found == 0; ++j) {
				if (place_at(objects_[j].place).path_view() == path_view) {
					found = j;
				}
			}
			const bool is_there = found != 0 || load_library(path_view, found);	// its place keeps a copy
			heap::free(path);
			if (!is_there) {
				return false;
			}
			if (found != i && objects_[i].needed_count < MAX_NEEDED) {
				objects_[i].needed[objects_[i].needed_count++] = static_cast<std::uint8_t>(found);
			}
		}
	}
	return true;
}


// The libraries' read-only pages become read-only; a snapshot made now
// keeps its code and read-only pages (SHARED: the space no longer owns
// them) and becomes RESIDENT
void Link::share_snapshots()
{
	for (std::uint32_t i = 1; i < object_count_; ++i) {
		const auto &object = objects_[i];
		for (std::uint32_t r = 0; r < object.range_count && object.is_new; ++r) {
			const auto &range = object.ranges[r];
			for (std::uintptr_t page = page_down(range.start); page < range.end && !range.is_writable;
				page += paging::PAGE_SIZE) {
				if (const auto frame = paging::frame_at(page); frame != frames::Frame::NONE) {
					snapshot_of(object.place, object.base, page) = frame;
					paging::map(page, frame, paging::USER | paging::SHARED
						| (range.is_executable ? 0 : paging::NO_EXECUTE));
				}
			}
		}
		if (object.relro.end > object.relro.start) {
			program::make_user_read_only(object.relro.start, page_down(object.relro.end));
		}
		if (object.is_new) {
			settle_place(object.place, files_.is_checked(place_at(object.place).path_view()));
		}
	}
}

// Each library after those it needs (depth first), into linked
void Link::list_in_order(const std::uint32_t index, Linked &linked)
{
	auto &object = objects_[index];
	if (object.is_listed) {
		return;
	}
	object.is_listed = true;
	for (std::uint32_t k = 0; k < object.needed_count; ++k) {
		list_in_order(object.needed[k], linked);
	}
	if (index != 0) {
		linked.places[linked.count] = static_cast<std::uint8_t>(object.place);
		linked.libraries[linked.count++] = arguments::Library{
			object.init_size != 0 ? object.base + object.init_array : 0,
			static_cast<std::uint32_t>(object.init_size / sizeof(std::uintptr_t)),
			object.fini_size != 0 ? object.base + object.fini_array : 0,
			static_cast<std::uint32_t>(object.fini_size / sizeof(std::uintptr_t))};
	}
}

// The link failed: the snapshots it made go, the ones it used are held
// by one user less
void Link::give_back()
{
	for (std::uint32_t i = 0; i < claimed_count_; ++i) {
		if (claimed_[i].is_made) {
			abandon_place(claimed_[i].place);
		} else {
			drop_place(claimed_[i].place);
		}
	}
}

bool Link::run(const elf::ProgramHeader *headers, const std::uint32_t count, Linked &linked)
{
	const elf::ProgramHeader *dynamic;
	if (!add_program(headers, count, dynamic)) {
		return false;
	}
	if (dynamic == nullptr) {
		return true;	// nothing to link
	}
	if (!load_needed() || !relocate_all()) {
		give_back();
		return false;
	}
	share_snapshots();
	list_in_order(0, linked);
	return true;
}

} // namespace qos::linker::detail
