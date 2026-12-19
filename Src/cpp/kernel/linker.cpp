// Shared libraries for programs (see qos/kernel/linker.h)
#include "qos/kernel/linker.h"
#include "qos/kernel/frames.h"
#include "qos/kernel/heap.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/randomness.h"
#include "qos/kernel/symbols.h"
#include "qos/memory.h"
#include "qos/spinlock.h"
#include "qos/string.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

using namespace std::literals;

// Internal to this file
namespace qos::linker::detail {

constexpr std::uint32_t MAX_OBJECTS = 1 + arguments::MAX_LIBRARIES;	// the program and its libraries
constexpr std::uint32_t MAX_NEEDED = 16;	// DT_NEEDED names of one object
using frames::Frame;

constexpr std::uint32_t MAX_RANGES = 8;	// PT_LOADs of one object
constexpr std::uint32_t MAX_PLACES = 32;	// library paths that have a place
constexpr std::uint32_t FIRST_SHIFT_PAGES = 0x4000;	// 64MB
constexpr std::uint32_t GAP_PAGES = 0x100;	// 1MB
constexpr std::uintptr_t PAGE_MASK = paging::PAGE_SIZE - 1;

// ---- The places: shared by every program, under places_lock ----

enum class State : std::uint8_t {
	UNUSED,		// no snapshot (no program uses it)
	LOADING,	// one link makes its snapshot (others wait)
	RESIDENT,	// users programs use it: its snapshot is there
	FREEING,	// its last user went: its snapshot is being freed (others wait)
};

// A library path: where it goes (the same address in every program; base
// and size are set once, with the first load), and its snapshot: the
// program headers it was loaded with, and per page of its extent a frame
// (snapshot, on the kernel heap, made with its address and kept for the
// boot, as the size is): a code or read-only page itself (shared), or a
// writable page's contents before relocation (its template). Only the link
// that holds it LOADING writes the snapshot; RESIDENT, nobody does.
struct Place {
	char *path;	// on the kernel heap, as long as it is; kept for the boot as the place is
	std::uint32_t path_length;
	std::uintptr_t base;
	std::uint32_t size;	// 0: no address yet
	frames::Frame *snapshot;	// size / PAGE_SIZE entries; nullptr: none yet
	State state;
	std::uint32_t users;
	elf::ProgramHeader headers[program::MAX_PROGRAM_HEADERS];
	std::uint32_t header_count;

	std::string_view path_view() const { return {path, path_length}; }
};

SpinLock places_lock;	// places[], place_count, next_base; held only for short updates
Place places[MAX_PLACES];
std::uint32_t place_count;
std::uintptr_t next_base = 0;	// 0: no library placed since boot

enum class Claim { RESIDENT, MAKE, FAILED };

// Claim path's place: RESIDENT (one more user: its snapshot stays while
// this link uses it), MAKE (this link makes the snapshot: LOADING), or
// FAILED (the table is full). Waits while another link loads or frees it.
Claim claim_place(const std::string_view path, std::uint32_t &index)
{
	// a copy for a new place, made before the lock (given back if the path has one)
	auto *const copy = static_cast<char *>(heap::allocate(static_cast<std::uint32_t>(path.size())));
	if (copy == nullptr) {
		return Claim::FAILED;
	}
	memcpy(copy, path.data(), path.size());
	bool is_copy_used = false;
	// the claim, or nothing while another link loads or frees the place
	const auto try_claim = [&]() -> std::optional<Claim> {
		const SpinLock::Hold hold{places_lock};
		std::uint32_t i = 0;
		while (i < place_count && places[i].path_view() != path) {
			++i;
		}
		if (i == place_count) {
			if (place_count == MAX_PLACES) {
				return Claim::FAILED;
			}
			auto &place = places[place_count++];
			place.path = copy;
			place.path_length = static_cast<std::uint32_t>(path.size());
			place.state = State::UNUSED;
			is_copy_used = true;
		}
		index = i;
		switch (places[i].state) {
		case State::RESIDENT:
			++places[i].users;
			return Claim::RESIDENT;
		case State::UNUSED:
			places[i].state = State::LOADING;
			return Claim::MAKE;
		case State::LOADING:
		case State::FREEING:
			break;	// another link's: wait for it
		}
		return std::nullopt;
	};
	std::optional<Claim> claim;
	while (!(claim = try_claim())) {
		asm volatile("pause");
	}
	if (!is_copy_used) {
		heap::free(copy);
	}
	return *claim;
}

// Give a place it makes its address (the first time) for size bytes;
// false if the area is full, or the library grew since it got its address
bool assign_address(const std::uint32_t index, const std::uint64_t size)
{
	// at random, once per boot (address space layout randomisation; the
	// shared pages hold no absolute addresses, so per program would work
	// too, but isn't done): the first up to FIRST_SHIFT_PAGES above
	// LIBRARY_START, each up to GAP_PAGES after the last one. Drawn before the lock (the generator may reseed).
	const auto first_shift = randomness::below(FIRST_SHIFT_PAGES + 1) * paging::PAGE_SIZE;
	const auto gap = randomness::below(GAP_PAGES + 1) * paging::PAGE_SIZE;
	const SpinLock::Hold hold{places_lock};
	auto &place = places[index];
	if (place.size != 0) {
		return size <= place.size;
	}
	next_base = next_base == 0 ? program::LIBRARY_START + first_shift : next_base + gap;
	if (next_base + size > program::LIBRARY_END) {
		return false;
	}
	place.base = next_base;
	place.size = static_cast<std::uint32_t>(size);
	next_base += static_cast<std::uintptr_t>(size);
	return true;
}

// Free a snapshot's frames (its place is LOADING or FREEING: this
// caller's alone)
void free_snapshot(const std::uint32_t index)
{
	auto &place = places[index];
	if (place.snapshot == nullptr) {
		return;
	}
	for (auto &entry : std::span{place.snapshot, place.size / paging::PAGE_SIZE}) {
		if (entry != Frame::NONE) {
			frames::free(entry);
			entry = Frame::NONE;
		}
	}
}

// The snapshot a link made is complete: its first user is that link
void settle_place(const std::uint32_t index)
{
	const SpinLock::Hold hold{places_lock};
	places[index].state = State::RESIDENT;
	places[index].users = 1;
}

// A link that was making the snapshot failed: what it made goes
void abandon_place(const std::uint32_t index)
{
	free_snapshot(index);
	const SpinLock::Hold hold{places_lock};
	places[index].state = State::UNUSED;
}

// One user less; the last one frees the snapshot
void drop_place(const std::uint32_t index)
{
	{
		const SpinLock::Hold hold{places_lock};
		auto &place = places[index];
		if (place.state != State::RESIDENT || place.users == 0 || --place.users != 0) {
			return;
		}
		place.state = State::FREEING;
	}
	free_snapshot(index);
	const SpinLock::Hold hold{places_lock};
	places[index].state = State::UNUSED;
}

// ---- Helpers ----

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

// The System V ABI's hash of a symbol name (DT_HASH)
std::uint32_t elf_hash(const std::string_view name)
{
	std::uint32_t hash = 0;
	for (const char c : name) {
		hash = (hash << 4) + static_cast<unsigned char>(c);
		const auto high = hash & 0xF0000000;
		if (high != 0) {
			hash ^= high >> 24;
		}
		hash &= ~high;
	}
	return hash;
}

Frame &snapshot_of(const std::uint32_t place, const std::uintptr_t base, const std::uintptr_t page)
{
	return places[place].snapshot[(page - base) / paging::PAGE_SIZE];
}

// Give a (LOADING) place with an address its table of snapshot frames,
// all NONE, the first time; false if the heap runs out
bool has_snapshot_table(Place &place)
{
	if (place.snapshot == nullptr) {
		const auto pages = place.size / paging::PAGE_SIZE;
		auto *const table = static_cast<Frame *>(heap::allocate(pages * sizeof(Frame)));
		if (table == nullptr) {
			return false;
		}
		for (auto &entry : std::span{table, pages}) {
			entry = Frame::NONE;
		}
		place.snapshot = table;
	}
	return true;
}

// Copy the page at page (in the active space) into a new frame: the
// template of a writable page. SCRATCH_PAGE: the boot processor's.
bool keep_template(Frame &entry, const std::uintptr_t page)
{
	const auto frame = frames::allocate();
	if (frame == Frame::NONE) {
		return false;
	}
	if (!paging::map(paging::SCRATCH_PAGE, frame, paging::WRITABLE | paging::NO_EXECUTE)) {
		frames::free(frame);
		return false;
	}
	memcpy(reinterpret_cast<void *>(paging::SCRATCH_PAGE), reinterpret_cast<const void *>(page), paging::PAGE_SIZE);
	paging::unmap(paging::SCRATCH_PAGE);
	entry = frame;
	return true;
}

// Fill the (mapped, writable) page at page from a template
bool copy_template(const Frame frame, const std::uintptr_t page)
{
	if (!paging::map(paging::SCRATCH_PAGE, frame, paging::NO_EXECUTE)) {
		return false;
	}
	memcpy(reinterpret_cast<void *>(page), reinterpret_cast<const void *>(paging::SCRATCH_PAGE), paging::PAGE_SIZE);
	paging::unmap(paging::SCRATCH_PAGE);
	return true;
}

// ---- One link: the program being loaded and its libraries ----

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
	std::uint32_t place;	// libraries: places[place]
	Range ranges[MAX_RANGES];
	std::uint32_t range_count;
	Range relro;
	std::uint32_t symtab, strtab, strsz, hash, symbol_count;
	std::uint32_t rel, rel_size, jmprel, jmprel_size;
	std::uint32_t init_array, init_size, fini_array, fini_size;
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
	bool relocate_table(std::uint32_t index, std::uint32_t table, std::uint32_t size);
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

// The name at offset in the object's string table; empty if it isn't one
std::string_view Link::name_at(const Object &object, const std::uint32_t offset) const
{
	if (object.strtab == 0 || offset >= object.strsz) {
		return {};
	}
	const auto *text = reinterpret_cast<const char *>(object.base + object.strtab + offset);
	const auto room = object.strsz - offset;
	const auto length = qos::strnlen(text, room);
	return length < room ? std::string_view{text, length} : std::string_view{};
}

const elf::Symbol &Link::symbol_at(const Object &object, const std::uint32_t index) const
{
	return reinterpret_cast<const elf::Symbol *>(object.base + object.symtab)[index];
}

// The object's definition of name, through its hash table; nullptr if it
// has none. With canonical, the program's PLT entry for a function it
// imports counts too (its address is the function's address everywhere).
const elf::Symbol *Link::find(const Object &object, const std::string_view name, const bool canonical) const
{
	if (object.hash == 0) {
		return nullptr;
	}
	const auto *table = reinterpret_cast<const std::uint32_t *>(object.base + object.hash);
	const auto buckets = table[0];
	const auto *chains = table + 2 + buckets;
	std::uint32_t index = table[2 + elf_hash(name) % buckets];
	for (std::uint32_t steps = 0; index != 0 && index < object.symbol_count && steps < object.symbol_count; ++steps) {
		const auto &symbol = symbol_at(object, index);
		if (name_at(object, symbol.name) == name) {
			if (symbol.section != elf::SHN_UNDEF) {
				return &symbol;
			}
			if (canonical && symbol.value != 0 && (symbol.info & 0xF) == elf::STT_FUNC) {
				return &symbol;
			}
			return nullptr;
		}
		index = chains[index];
	}
	return nullptr;
}

// Where name is for a reference from objects_[from]: the program, the
// libraries in load order, then the module exports for programs. With
// skip_program (R_386_COPY) not the program, nor the modules. False if
// nothing defines it.
bool Link::resolve(const std::uint32_t from, const std::string_view name, const bool skip_program,
	std::uintptr_t &address, std::uint32_t &defined_in) const
{
	for (std::uint32_t i = skip_program ? 1 : 0; i < object_count_; ++i) {
		const auto *symbol = find(objects_[i], name, i == 0 && from != 0);
		if (symbol != nullptr) {
			address = objects_[i].base + symbol->value;
			defined_in = i;
			return true;
		}
	}
	if (skip_program) {
		return false;
	}
	const auto id = symbols::lookup(name);
	if (id == symbols::NONE || symbols::is_modules_only(id)) {
		return false;
	}
	address = symbols::trampoline_address(id);
	defined_in = MAX_OBJECTS;
	return true;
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
	const auto &resident = places[place];	// RESIDENT and held: nobody changes it
	for (std::uint32_t i = 0; i < resident.header_count; ++i) {
		const auto &segment = resident.headers[i];
		if (segment.type != elf::PT_LOAD || segment.memsz == 0) {
			continue;
		}
		const auto start = page_down(resident.base + segment.vaddr);
		const auto end = page_up(std::uint64_t{resident.base} + segment.vaddr + segment.memsz);
		for (std::uintptr_t page = start; page < end; page += paging::PAGE_SIZE) {
			const auto entry = snapshot_of(place, resident.base, page);
			if (entry == Frame::NONE) {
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
	const auto &loading = places[place];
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
	auto &loading = places[place];	// LOADING: this link's alone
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
	auto &object = objects_[object_count_];
	object = Object{};
	object.is_new = claim == Claim::MAKE;
	if (object.is_new ? !read_headers(path, place) || !map_from_file(path, place) : !map_from_snapshot(place)) {
		return false;
	}
	object.base = places[place].base;
	object.place = place;
	const elf::ProgramHeader *dynamic;
	if (!add_segments(object, places[place], dynamic) || !parse_dynamic(object, *dynamic, true)) {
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
				if (places[objects_[j].place].path_view() == path_view) {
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

// Apply one relocation table of objects_[index]
bool Link::relocate_table(const std::uint32_t index, const std::uint32_t table, const std::uint32_t size)
{
	const auto &object = objects_[index];
	if (size == 0) {
		return true;
	}
	if (size % sizeof(elf::Relocation) != 0 || !inside(object, object.base + table, size)) {
		return false;
	}
	const auto *relocations = reinterpret_cast<const elf::Relocation *>(object.base + table);
#if defined(__x86_64__)
	// x86-64: the same kinds on 8-byte words, the addend in the relocation
	for (std::uint32_t i = 0; i < size / sizeof(elf::Relocation); ++i) {
		const auto &relocation = relocations[i];
		const auto type = elf::relocation_type(relocation);
		const auto symbol_index = elf::relocation_symbol(relocation);
		const std::uintptr_t where = object.base + relocation.offset;
		constexpr std::uint32_t WORD = sizeof(std::uintptr_t);
		if (type == elf::R_X86_64_NONE) {
			continue;
		}
		if (type == elf::R_X86_64_RELATIVE) {
			if (symbol_index != 0 || where % WORD != 0 || !may_write(index, where, WORD)) {
				return false;
			}
			*reinterpret_cast<std::uintptr_t *>(where) = object.base + static_cast<std::uintptr_t>(relocation.addend);
			continue;
		}
		if ((type != elf::R_X86_64_64 && type != elf::R_X86_64_GLOB_DAT && type != elf::R_X86_64_JUMP_SLOT
			    && type != elf::R_X86_64_COPY)
			|| symbol_index == 0 || symbol_index >= object.symbol_count) {
			return false;	// ifunc (R_X86_64_IRELATIVE), TLS, ...: refused
		}
		const auto &symbol = symbol_at(object, symbol_index);
		const auto name = name_at(object, symbol.name);
		if (name.empty()) {
			return false;
		}
		std::uintptr_t address = 0;
		std::uint32_t defined_in = 0;
		if (type == elf::R_X86_64_COPY) {
			// the program's copy of a library's variable, with its first value
			if (index != 0 || !resolve(index, name, true, address, defined_in) || !may_write(index, where, symbol.size)
				|| !inside(objects_[defined_in], address, symbol.size)) {
				name_failure(failure_.import, name);
				return false;
			}
			memcpy(reinterpret_cast<void *>(where), reinterpret_cast<const void *>(address), symbol.size);
			continue;
		}
		if (where % WORD != 0 || !may_write(index, where, WORD)) {
			return false;
		}
		if (!resolve(index, name, false, address, defined_in)) {
			if ((symbol.info >> 4) != elf::STB_WEAK) {
				name_failure(failure_.import, name);
				return false;
			}
			address = 0;	// an undefined weak symbol
		}
		*reinterpret_cast<std::uintptr_t *>(where) =
			type == elf::R_X86_64_64 ? address + static_cast<std::uintptr_t>(relocation.addend) : address;
	}
#else
	for (std::uint32_t i = 0; i < size / sizeof(elf::Relocation); ++i) {
		const auto &relocation = relocations[i];
		const std::uint32_t type = relocation.info & 0xFF;
		const std::uint32_t symbol_index = relocation.info >> 8;
		const std::uintptr_t where = object.base + relocation.offset;
		if (type == elf::R_386_NONE) {
			continue;
		}
		if (type == elf::R_386_RELATIVE) {
			if (symbol_index != 0 || where % 4 != 0 || !may_write(index, where, 4)) {
				return false;
			}
			*reinterpret_cast<std::uint32_t *>(where) += object.base;
			continue;
		}
		if ((type != elf::R_386_32 && type != elf::R_386_GLOB_DAT && type != elf::R_386_JUMP_SLOT
			    && type != elf::R_386_COPY)
			|| symbol_index == 0 || symbol_index >= object.symbol_count) {
			return false;	// ifunc (R_386_IRELATIVE), TLS, ...: refused
		}
		const auto &symbol = symbol_at(object, symbol_index);
		const auto name = name_at(object, symbol.name);
		if (name.empty()) {
			return false;
		}
		std::uintptr_t address = 0;
		std::uint32_t defined_in = 0;
		if (type == elf::R_386_COPY) {
			// the program's copy of a library's variable, with its first value
			if (index != 0 || !resolve(index, name, true, address, defined_in) || !may_write(index, where, symbol.size)
				|| !inside(objects_[defined_in], address, symbol.size)) {
				name_failure(failure_.import, name);
				return false;
			}
			memcpy(reinterpret_cast<void *>(where), reinterpret_cast<const void *>(address), symbol.size);
			continue;
		}
		if (where % 4 != 0 || !may_write(index, where, 4)) {
			return false;
		}
		if (!resolve(index, name, false, address, defined_in)) {
			if ((symbol.info >> 4) != elf::STB_WEAK) {
				name_failure(failure_.import, name);
				return false;
			}
			address = 0;	// an undefined weak symbol
		}
		auto &word = *reinterpret_cast<std::uint32_t *>(where);
		word = type == elf::R_386_32 ? word + address : address;
	}
#endif
	return true;
}

// Every object's relocations: the libraries first, so a variable the
// program copies (R_386_COPY) has its relocated value then
bool Link::relocate_all()
{
	for (std::uint32_t i = 1; i <= object_count_; ++i) {
		const auto index = i % object_count_;	// 1, 2, ..., then 0
		const auto &object = objects_[index];
		if (!relocate_table(index, object.rel, object.rel_size)
			|| !relocate_table(index, object.jmprel, object.jmprel_size)) {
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
	for (std::uint32_t i = 1; i < object_count_; ++i) {
		const auto &object = objects_[i];
		for (std::uint32_t r = 0; r < object.range_count && object.is_new; ++r) {
			const auto &range = object.ranges[r];
			for (std::uintptr_t page = page_down(range.start); page < range.end && !range.is_writable;
				page += paging::PAGE_SIZE) {
				if (const auto frame = paging::frame_at(page); frame != Frame::NONE) {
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
			settle_place(object.place);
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

using namespace qos::linker::detail;

namespace qos::linker {

QOS_CALL bool link(const program::Files &files, const elf::ProgramHeader *headers, const std::uint32_t count,
	Linked &linked, program::Failure &failure)
{
	linked.count = 0;
	failure.library.length = 0;
	Link link{files, failure};
	return link.run(headers, count, linked);
}

QOS_CALL void retain(const std::uint8_t *held, const std::uint32_t count)
{
	const SpinLock::Hold hold{places_lock};
	for (std::uint32_t i = 0; i < count; ++i) {
		++places[held[i]].users;	// RESIDENT: the program copied uses it
	}
}

QOS_CALL void release(const std::uint8_t *held, const std::uint32_t count)
{
	for (std::uint32_t i = 0; i < count; ++i) {
		drop_place(held[i]);
	}
}

} // namespace qos::linker
