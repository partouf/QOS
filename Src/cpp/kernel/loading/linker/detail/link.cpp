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
	object.dynamic = object.base + dynamic.vaddr;
	object.dynamic_count = static_cast<std::uint32_t>(dynamic.memsz / sizeof(elf::Dynamic));
	for (std::uint32_t i = 0; i < object.dynamic_count && entries[i].tag != elf::DT_NULL; ++i) {
		const auto value = entries[i].value;
		switch (entries[i].tag) {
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
			break;	// DT_NEEDED (next_needed), DT_SONAME, DT_FLAGS, DT_RELCOUNT, DT_PLTGOT, ...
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

// The DT_NEEDED name after entry (from 0) of the object's PT_DYNAMIC: false
// when there is none; an empty name is not a name
bool Link::next_needed(const Object &object, std::uint32_t &entry, std::string_view &name) const
{
	const auto *entries = reinterpret_cast<const elf::Dynamic *>(object.dynamic);
	for (; entry < object.dynamic_count && entries[entry].tag != elf::DT_NULL; ++entry) {
		if (entries[entry].tag == elf::DT_NEEDED) {
			name = name_at(object, static_cast<std::uint32_t>(entries[entry++].value));
			return true;
		}
	}
	return false;
}

// The library loaded for name in this link, 0 if none (0 is the program)
std::uint32_t Link::index_named(const std::string_view name) const
{
	for (std::uint32_t i = 1; i < objects_.size(); ++i) {
		if (objects_[i].name == name) {
			return i;
		}
	}
	return 0;
}

// The program's own segments and tables (objects_[0]); dynamic is nullptr
// if it has no PT_DYNAMIC
bool Link::add_program(const elf::ProgramHeader *headers, const std::uint32_t count, const elf::ProgramHeader *&dynamic)
{
	if (!objects_.push(Object{})) {
		return false;
	}
	auto &object = objects_[0];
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
bool Link::map_from_snapshot(Place &resident)
{
	// RESIDENT and held: nobody changes it
	for (std::uint32_t i = 0; i < resident.header_count; ++i) {
		const auto &segment = resident.headers[i];
		if (segment.type != elf::PT_LOAD || segment.memsz == 0) {
			continue;
		}
		const auto start = page_down(resident.base + segment.vaddr);
		const auto end = page_up(std::uint64_t{resident.base} + segment.vaddr + segment.memsz);
		for (std::uintptr_t page = start; page < end; page += paging::PAGE_SIZE) {
			const auto entry = snapshot_of(resident, page);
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
bool Link::map_from_file(const std::string_view path, Place &loading)
{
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
				if (!keep_template(snapshot_of(loading, page), page)) {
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
bool Link::read_headers(const std::string_view path, Place &loading)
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
	// loading is LOADING: this link's alone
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
	return extent != 0 && assign_address(loading, extent) && has_snapshot_table(loading);
}

// Load the library at path (found for name) into the active space as the
// next object: from its snapshot if programs use it, else from its file
// (making the snapshot)
bool Link::load_library(const std::string_view path, const std::string_view name, std::uint32_t &index)
{
	if (!claimed_.has_room() || !objects_.has_room()) {
		return false;
	}
	Place *place;
	const auto claim = claim_place(path, place);
	if (claim == Claim::FAILED) {
		return false;
	}
	claimed_.push(Claimed{place, claim == Claim::MAKE});
	// a snapshot others made without checking it, for a load that checks
	// (it is RESIDENT and held: its flag doesn't change meanwhile)
	if (claim == Claim::RESIDENT && !place->is_checked && !files_.may_share_unchecked(path)) {
		return false;
	}
	Object object{};
	object.is_new = claim == Claim::MAKE;
	if (object.is_new ? !read_headers(path, *place) || !map_from_file(path, *place) : !map_from_snapshot(*place)) {
		return false;
	}
	object.base = place->base;
	object.place = place;
	object.name = name;
	const elf::ProgramHeader *dynamic;
	if (!add_segments(object, *place, dynamic) || !parse_dynamic(object, *dynamic, true)) {
		return false;
	}
	index = objects_.size();
	objects_.push(object);
	return true;
}

// Load what objects_[index] needs that this link hasn't loaded yet, and
// note what it needs
bool Link::load_needed_by(const std::uint32_t index)
{
	std::uint32_t entry = 0;
	std::string_view name;
	// objects_ grows meanwhile: an object is always taken anew by its index
	while (next_needed(objects_[index], entry, name)) {
		if (name.empty()) {
			return false;
		}
		if (name.find(".so"sv) == std::string_view::npos) {
			continue;	// a module's import library: its exports are bound by name
		}
		auto found = index_named(name);
		if (found == 0) {
			char *path;
			std::uint32_t length;
			const auto needed_by = index == 0 ? std::string_view{} : objects_[index].place->path_view();
			const auto search = search_.find(name, needed_by, path, length);
			if (search != Found::FOUND) {
				if (search == Found::MISSING) {
					name_failure(failure_.library, name);
				}
				return false;
			}
			const std::string_view path_view{path, length};
			for (std::uint32_t j = 1; j < objects_.size() && found == 0; ++j) {
				found = objects_[j].place->path_view() == path_view ? j : 0;	// another name for it (a link)
			}
			const bool is_there = found != 0 || load_library(path_view, name, found);	// its place keeps a copy
			heap::free(path);
			if (!is_there) {
				return false;
			}
		}
		if (found != index && !needs_.push(Needs{index, found})) {
			return false;
		}
	}
	return true;
}

// Load what every object needs, breadth first (the order symbols are
// looked up in)
bool Link::load_needed()
{
	for (std::uint32_t i = 0; i < objects_.size(); ++i) {
		if (!load_needed_by(i)) {
			return false;
		}
	}
	return true;
}

// The libraries' read-only pages become read-only; a snapshot made now
// keeps its code and read-only pages (SHARED: the space no longer owns
// them) and becomes RESIDENT
void Link::share_snapshots()
{
	for (std::uint32_t i = 1; i < objects_.size(); ++i) {
		const auto &object = objects_[i];
		for (std::uint32_t r = 0; r < object.range_count && object.is_new; ++r) {
			const auto &range = object.ranges[r];
			for (std::uintptr_t page = page_down(range.start); page < range.end && !range.is_writable;
				page += paging::PAGE_SIZE) {
				if (const auto frame = paging::frame_at(page); frame != frames::Frame::NONE) {
					snapshot_of(*object.place, page) = frame;
					paging::map(page, frame, paging::USER | paging::SHARED
						| (range.is_executable ? 0 : paging::NO_EXECUTE));
				}
			}
		}
		if (object.relro.end > object.relro.start) {
			program::make_user_read_only(object.relro.start, page_down(object.relro.end));
		}
		if (object.is_new) {
			settle_place(*object.place, files_.is_checked(object.place->path_view()));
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
	for (std::uint32_t k = 0; k < needs_.size(); ++k) {
		if (needs_[k].from == index) {
			list_in_order(needs_[k].to, linked);
		}
	}
	if (index != 0) {
		linked.places[linked.count] = object.place;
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
	for (std::uint32_t i = 0; i < claimed_.size(); ++i) {
		if (claimed_[i].is_made) {
			abandon_place(*claimed_[i].place);
		} else {
			drop_place(*claimed_[i].place);
		}
	}
}

bool Link::run(const elf::ProgramHeader *headers, const std::uint32_t count, Linked *&linked)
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
	if (objects_.size() > 1 && (linked = make_linked(objects_.size() - 1)) == nullptr) {
		give_back();
		return false;
	}
	share_snapshots();
	if (linked != nullptr) {
		linked->count = 0;	// list_in_order counts them in
		list_in_order(0, *linked);
	}
	return true;
}

} // namespace qos::linker::detail
