// Paging (see qos/kernel/paging.h)
#include "qos/kernel/paging.h"
#include "qos/cpuid.h"
#include "qos/kernel/kernel_layout.h"
#include "qos/kernel/frames.h"
#include "qos/memory.h"

#include <cstdint>

namespace qos::paging::detail {

// Each table is exactly one page and must start on a page boundary.
// In .bss: zero (= not present) until init() fills them in.
struct alignas(PAGE_SIZE) Table {
	Entry entries[ENTRIES];
};
static_assert(sizeof(Table) == PAGE_SIZE);

constexpr std::uint32_t LOW_TABLES = KERNEL_LOW_END / TABLE_COVERS;	// linear 0 .. 4MB
constexpr std::uint32_t KERNEL_AREA_TABLES = (KERNEL_AREA_END - KERNEL_AREA_START) / TABLE_COVERS;
static_assert(KERNEL_LOW_END % TABLE_COVERS == 0 && (KERNEL_AREA_END - KERNEL_AREA_START) % TABLE_COVERS == 0);

Table kernel_directories[DIRECTORIES];	// the kernel's space
Table low_tables[LOW_TABLES];
Table kernel_area_tables[KERNEL_AREA_TABLES];	// static: shared by every address space
#if defined(__x86_64__)
// In long mode a page each: CR3 points to the PML4, whose entry 0 is the
// PDPT (entries 0..3: the directories) and RECURSIVE_SLOT the PML4 itself
Table kernel_pdpt;
Table kernel_pml4;
// The top 2GB, where QKernel runs: its PDPT (PML4 entry KERNEL_SLOT) and
// the directory over its first 4MB (that PDPT's entry KERNEL_DIRECTORY),
// whose entries are low_tables again: the low 4MB at KERNEL_BASE too. Every
// space shares them (finish_space copies the PML4 entry).
Table kernel_high_pdpt;
Table kernel_high_directory;
// The directory over the kernel area (that PDPT's entry KERNEL_AREA_DIRECTORY)
Table kernel_area_directory;
constexpr std::uint32_t KERNEL_SLOT = (KERNEL_BASE >> 39) % ENTRIES;
constexpr std::uint32_t KERNEL_DIRECTORY = (KERNEL_BASE >> 30) % ENTRIES;
constexpr std::uint32_t KERNEL_AREA_DIRECTORY = (KERNEL_AREA_START >> 30) % ENTRIES;
static_assert(KERNEL_AREA_DIRECTORY == 511 && (KERNEL_AREA_END - 1) >> 30 == KERNEL_AREA_START >> 30);
static_assert(KERNEL_SLOT == 511 && KERNEL_DIRECTORY == 510 && KERNEL_SLOT != RECURSIVE_SLOT
	&& KERNEL_BASE % (std::uintptr_t{1} << 30) == 0);
static_assert(qos::LOW_MEMORY == KERNEL_BASE, "qos/memory.h sees low memory where QKernel runs");
#else
// With PAE, CR3 points here: one entry per directory (only PRESENT and the
// address: the other bits are reserved there)
alignas(32) std::uint64_t kernel_pdpt[4];
#endif

constexpr std::uintptr_t ADDRESS_MASK = ~std::uintptr_t{PAGE_SIZE - 1};
// CR3's address: the directory's (a page), with PAE the PDPT's (32 bytes
// aligned: the kernel's is in .bss), in long mode the PML4's (a page)
constexpr std::uintptr_t CR3_ADDRESS_MASK = PAE && !LONG_MODE ? ~std::uintptr_t{31} : ADDRESS_MASK;
constexpr Entry ENTRY_NO_EXECUTE = PAE ? static_cast<Entry>(1ull << 63) : 0;

bool is_no_execute_on;	// EFER.NXE set: init()

// Valid for an address in the low 4GB or (long mode) the lower half and the
// top 2GB: of its canonical 48 bits, so it fits 32 bits (2^27 directories of
// 2MB; the upper half's after the lower half's)
std::uint32_t directory_index(const std::uintptr_t address)
{
#if defined(__x86_64__)
	constexpr std::uintptr_t CANONICAL_BITS = (std::uintptr_t{1} << 48) - 1;
	return static_cast<std::uint32_t>((address & CANONICAL_BITS) / TABLE_COVERS);
#else
	return address / TABLE_COVERS;
#endif
}
std::uint32_t table_index(const std::uintptr_t address) { return (address / PAGE_SIZE) % ENTRIES; }

using frames::Frame;

// The frame an entry points to: its address is in bits 12 to 51 (PAE), or 12
// to 31. Here and in make_entry addresses may be above 4GB
constexpr Entry ENTRY_ADDRESS = static_cast<Entry>(PAE ? 0x000FFFFFFFFFF000ull : 0xFFFFF000ull);
Frame frame_of(const Entry entry) { return frames::frame_at(entry & ENTRY_ADDRESS); }

// An entry for frame with flags (PRESENT added; NO_EXECUTE becomes the NX
// bit when that is on)
Entry make_entry(const Frame frame, const std::uint32_t flags)
{
	Entry entry = static_cast<Entry>(frame) * PAGE_SIZE | (flags & ~ADDRESS_MASK & ~NO_EXECUTE) | PRESENT;
	if ((flags & NO_EXECUTE) != 0 && is_no_execute_on) {
		entry |= ENTRY_NO_EXECUTE;
	}
	return entry;
}

// Store an entry the CPU (another processor's page walk too) may read
// meanwhile: with PAE in 32-bit code in two halves, the one with PRESENT
// last when it is set and first when it is cleared (64-bit code stores it
// at once)
void store(Entry &slot, const Entry value)
{
	if constexpr (sizeof(Entry) > sizeof(std::uintptr_t)) {
		auto *words = reinterpret_cast<volatile std::uint32_t *>(&slot);
		const auto low = static_cast<std::uint32_t>(value);
		const auto high = static_cast<std::uint32_t>(static_cast<std::uint64_t>(value) >> 32);
		if ((low & PRESENT) != 0) {
			words[1] = high;
			words[0] = low;
		} else {
			words[0] = low;
			words[1] = high;
		}
	} else {
		*reinterpret_cast<volatile Entry *>(&slot) = value;
	}
}

// Through the recursive mapping (only valid once paging is on): all
// directories as one array, and a page table by its directory index
Entry *directory() { return reinterpret_cast<Entry *>(PAGE_DIRECTORY); }
Entry *table(const std::uint32_t index)
{
	return reinterpret_cast<Entry *>(PAGE_TABLES + std::uintptr_t{index} * PAGE_SIZE);
}

// The address the page table at directory index d covers from
// (long mode: sign-extended from bit 47, the upper half's indices come
// after the lower half's)
std::uintptr_t covered_from(const std::uint32_t d)
{
	const auto address = std::uintptr_t{d} * TABLE_COVERS;
#if defined(__x86_64__)
	constexpr std::uintptr_t UPPER_HALF = std::uintptr_t{1} << 47;
	return address >= UPPER_HALF ? address | ~(2 * UPPER_HALF - 1) : address;
#else
	return address;
#endif
}

#if defined(__x86_64__)
// Above the directories, in long mode: the PML4's entries (one per 512GB)
// and every PDPT's entries one after another (one per 1GB), through the
// recursive slot; a PDPT's entries are there only while the PML4's entry
// over it is present
constexpr std::uint32_t DIRECTORIES_PER_MAP_ENTRY = ENTRIES * ENTRIES;	// directory indices per PML4 entry
constexpr std::uint32_t HIGH_FIRST = HIGH_USER_START / TABLE_COVERS;	// the first directory index above 4GB
constexpr std::uint32_t HIGH_END = HIGH_USER_END / TABLE_COVERS;
static_assert(HIGH_FIRST == DIRECTORY_ENTRIES && HIGH_END % DIRECTORIES_PER_MAP_ENTRY == 0);
// The top 2GB's directory indices, where QKernel runs (for_each_page)
constexpr std::uint32_t KERNEL_FIRST = (KERNEL_BASE & 0x0000FFFFFFFFFFFF) / TABLE_COVERS;
constexpr std::uint32_t KERNEL_END = KERNEL_FIRST + (std::uintptr_t{1} << 31) / TABLE_COVERS;
Entry *map_entries() { return reinterpret_cast<Entry *>(PAGE_MAP); }
Entry *pointer_entries() { return reinterpret_cast<Entry *>(PAGE_DIRECTORY_POINTERS); }
#endif

// Whether page lies where a directory index is meaningful: below
// HIGH_USER_END in long mode (no wrap-around of directory_index), anywhere
// in 32-bit code
bool is_indexable(const std::uintptr_t page)
{
#if defined(__x86_64__)
	return page < HIGH_USER_END || page >= KERNEL_BASE;
#else
	static_cast<void>(page);
	return true;
#endif
}

// Whether directory entry d can be read in the active space: the low 4GB's
// always (but the recursive part in 32-bit code), above it once the PML4
// and PDPT entries over it are present
bool has_directory(const std::uint32_t d)
{
#if defined(__x86_64__)
	if (d >= DIRECTORY_ENTRIES) {
		return (d < HIGH_END || (d >= KERNEL_FIRST && d < KERNEL_END)) && (map_entries()[d / DIRECTORIES_PER_MAP_ENTRY] & PRESENT) != 0
			&& (pointer_entries()[d / ENTRIES] & PRESENT) != 0;
	}
#endif
	return d < RECURSIVE_FIRST;
}

// Whether page's page table exists in the active space; its directory
// index into d
bool has_table(const std::uintptr_t page, std::uint32_t &d)
{
	if (!is_indexable(page)) {
		return false;
	}
	d = directory_index(page);
	return has_directory(d) && (directory()[d] & PRESENT) != 0;
}

// Forget the cached translation (TLB entry) of one page (invlpg: 486+)
void invalidate(const std::uintptr_t address)
{
	asm volatile("invlpg [%0]" : : "r"(address) : "memory");
}

// Directory entries that belong to the kernel's part of every space (the
// recursive ones are each space's own). In long mode not the low 4MB: QKernel
// sees it at KERNEL_BASE (PML4 entry KERNEL_SLOT, every space's), so only
// the kernel's own space has it at its own addresses too (the APs' start,
// the boot's reads of the BIOS's data); in programs' spaces it is free.
bool is_kernel_entry(const std::uint32_t index)
{
	if constexpr (LONG_MODE) {
		return false;	// the kernel area is in the top 2GB too
	}
	return index < directory_index(KERNEL_LOW_END)
		|| (index >= directory_index(KERNEL_AREA_START) && index < directory_index(KERNEL_AREA_END));
}

// Whether [address, address + length) is in the user range with flags set
// in every page's directory and table entry
bool user_pages_have(const std::uintptr_t address, const std::uint32_t length, const std::uint32_t flags)
{
	if (!is_user_range(address, length)) {
		return false;
	}
	const std::uint64_t end = std::uint64_t{address} + length;
	for (std::uint64_t page = address & ADDRESS_MASK; page < end; page += PAGE_SIZE) {
		const auto d = directory_index(static_cast<std::uintptr_t>(page));
		if (!has_directory(d) || (directory()[d] & flags) != flags
			|| (table(d)[table_index(static_cast<std::uintptr_t>(page))] & flags) != flags) {
			return false;
		}
	}
	return true;
}

#if defined(__x86_64__)
// A new zeroed table at the level above, for slot, which is seen afterwards
// at its recursive address entries; false if no frame is left
bool make_level(Entry &slot, Entry *const entries)
{
	const auto frame = frames::allocate_low();
	if (frame == frames::Frame::NONE) {
		return false;
	}
	store(slot, make_entry(frame, WRITABLE | USER));	// the levels below decide
	invalidate(reinterpret_cast<std::uintptr_t>(entries));	// its recursive address is new
	for (std::uint32_t i = 0; i < ENTRIES; ++i) {
		entries[i] = 0;
	}
	return true;
}

// Directory d above 4GB, with the PML4 and PDPT entries over it made as
// needed; false if no frame is left
bool make_directory(const std::uint32_t d)
{
	const auto map_index = d / DIRECTORIES_PER_MAP_ENTRY;
	if ((map_entries()[map_index] & PRESENT) == 0
		&& !make_level(map_entries()[map_index], &pointer_entries()[map_index * ENTRIES])) {
		return false;
	}
	const auto pointer_index = d / ENTRIES;
	return (pointer_entries()[pointer_index] & PRESENT) != 0
		|| make_level(pointer_entries()[pointer_index], &directory()[pointer_index * ENTRIES]);
}
#endif

// The next directory index from d on, below end, whose page table exists in
// the active space; end if none. A missing PML4 or PDPT entry (long mode,
// above 4GB) is skipped as a whole: 512GB or 1GB at a time.
std::uint32_t next_table(std::uint32_t d, const std::uint32_t end)
{
	while (d < end) {
#if defined(__x86_64__)
		if (d >= DIRECTORY_ENTRIES) {
			if ((map_entries()[d / DIRECTORIES_PER_MAP_ENTRY] & PRESENT) == 0) {
				d = (d / DIRECTORIES_PER_MAP_ENTRY + 1) * DIRECTORIES_PER_MAP_ENTRY;
				continue;
			}
			if ((pointer_entries()[d / ENTRIES] & PRESENT) == 0) {
				d = (d / ENTRIES + 1) * ENTRIES;
				continue;
			}
		}
#endif
		if (has_directory(d) && (directory()[d] & PRESENT) != 0) {
			return d;
		}
		++d;
	}
	return end;
}

// The user ranges as directory indices: the low one, and above 4GB (long mode)
struct DirectoryRange {
	std::uint32_t first;
	std::uint32_t end;
};
#if defined(__x86_64__)
constexpr DirectoryRange USER_RANGES[] = {{USER_START / TABLE_COVERS, USER_END / TABLE_COVERS}, {HIGH_FIRST, HIGH_END}};
#else
constexpr DirectoryRange USER_RANGES[] = {{USER_START / TABLE_COVERS, USER_END / TABLE_COVERS}};
#endif

// The directory indices for_each_page walks: all of the low 4GB but
// the recursive mapping, and in long mode the user range above it and the
// top 2GB
#if defined(__x86_64__)
constexpr DirectoryRange PAGE_RANGES[] = {{0, DIRECTORY_ENTRIES}, {HIGH_FIRST, HIGH_END}, {KERNEL_FIRST, KERNEL_END}};
#else
constexpr DirectoryRange PAGE_RANGES[] = {{0, RECURSIVE_FIRST}};
#endif

// In a directory entry: it maps a whole table's worth of memory itself (a
// large page; QOS's own tables have none, the CPU's format allows them)
constexpr Entry LARGE_PAGE = 1u << 7;
// The CPU sets these itself: not part of a page's flags
constexpr Entry ACCESSED_AND_DIRTY = (1u << 5) | (1u << 6);

// The flags map() would be given for entry (NO_EXECUTE from the NX bit)
std::uint32_t flags_of(const Entry entry)
{
	const auto flags = static_cast<std::uint32_t>(entry & ~ADDRESS_MASK & ~ACCESSED_AND_DIRTY) & ~NO_EXECUTE;
	return (entry & ENTRY_NO_EXECUTE) != 0 ? flags | NO_EXECUTE : flags;
}

// visit(d) for each user page table of the active space
template <typename Visit>
void for_each_user_table(const Visit visit)
{
	for (const auto &range : USER_RANGES) {
		for (auto d = next_table(range.first, range.end); d < range.end; d = next_table(d + 1, range.end)) {
			visit(d);
		}
	}
}

// A frame of a table in QKernel's image
Frame frame_of(const void *const table) { return image_frame(table); }

// A zeroed low frame, mapped at SCRATCH_PAGE as Entry[ENTRIES]; NONE if none is left
Frame new_table_at_scratch()
{
	const auto frame = frames::allocate_low();
	if (frame == Frame::NONE) {
		return Frame::NONE;
	}
	if (!map(SCRATCH_PAGE, frame, WRITABLE | NO_EXECUTE)) {
		frames::free(frame);
		return Frame::NONE;
	}
	auto *entries = reinterpret_cast<Entry *>(SCRATCH_PAGE);
	for (std::uint32_t i = 0; i < ENTRIES; ++i) {
		entries[i] = 0;
	}
	return frame;
}

#if defined(__x86_64__)
// The top of a new space in long mode, over its directories: a PDPT
// (entries 0..3 the directories) and the PML4 (entry 0 the PDPT,
// RECURSIVE_SLOT itself). The upper levels allow everything (WRITABLE,
// USER): the directories' and tables' entries decide. Frees the
// directories if a frame is missing; 0 then.
Space finish_space(const Frame (&directories)[DIRECTORIES])
{
	const auto free_all = [&](const Frame pdpt) {
		unmap(SCRATCH_PAGE);
		for (const auto frame : directories) {
			frames::free(frame);
		}
		if (pdpt != Frame::NONE) {
			frames::free(pdpt);
		}
		return Space{0};
	};
	const auto pdpt = new_table_at_scratch();
	if (pdpt == Frame::NONE) {
		return free_all(Frame::NONE);
	}
	auto *entries = reinterpret_cast<Entry *>(SCRATCH_PAGE);
	for (std::uint32_t k = 0; k < DIRECTORIES; ++k) {
		entries[k] = make_entry(directories[k], WRITABLE | USER);
	}
	unmap(SCRATCH_PAGE);
	const auto pml4 = new_table_at_scratch();
	if (pml4 == Frame::NONE) {
		return free_all(pdpt);
	}
	entries[0] = make_entry(pdpt, WRITABLE | USER);
	entries[RECURSIVE_SLOT] = make_entry(pml4, WRITABLE | NO_EXECUTE);
	entries[KERNEL_SLOT] = kernel_pml4.entries[KERNEL_SLOT];
	unmap(SCRATCH_PAGE);
	return frames::low_address(pml4);
}
#endif

} // namespace qos::paging::detail

using namespace qos::paging::detail;

namespace qos::paging {

QOS_CALL bool map(const std::uintptr_t page, const Frame frame, const std::uint32_t flags)
{
	if (!is_indexable(page)) {
		return false;
	}
	const auto d = directory_index(page);
#if defined(__x86_64__)
	if (d >= DIRECTORY_ENTRIES && d < KERNEL_FIRST && ((flags & USER) == 0 || !make_directory(d))) {
		return false;	// above 4GB only programs' pages, and the top 2GB's kernel ones
	}
#endif
	if (!has_directory(d)) {
		return false;
	}

	if ((directory()[d] & PRESENT) == 0) {
		// no page table for this part yet: take a frame and clear it
		const auto new_table = frames::allocate_low();
		if (new_table == Frame::NONE) {
			return false;
		}
		store(directory()[d], make_entry(new_table, WRITABLE | (flags & USER)));
		invalidate(reinterpret_cast<std::uintptr_t>(table(d)));	// its recursive address is new
		for (std::uint32_t i = 0; i < ENTRIES; ++i) {
			table(d)[i] = 0;
		}
	}

	store(table(d)[table_index(page)], make_entry(frame, flags));
	invalidate(page);
	return true;
}

QOS_CALL void make_read_only(const std::uintptr_t page)
{
	std::uint32_t d = 0;
	if (!has_table(page, d)) {
		return;
	}
	auto &entry = table(d)[table_index(page)];
	if ((entry & PRESENT) != 0) {
		store(entry, entry & ~static_cast<Entry>(WRITABLE));
		invalidate(page);
	}
}

QOS_CALL bool has_flags(const std::uintptr_t page, const std::uint32_t flags)
{
	std::uint32_t d = 0;
	return has_table(page, d) && (table(d)[table_index(page)] & (flags | PRESENT)) == (flags | PRESENT);
}

QOS_CALL bool is_executable(const std::uintptr_t page)
{
	std::uint32_t d = 0;
	return has_table(page, d) && (table(d)[table_index(page)] & (PRESENT | ENTRY_NO_EXECUTE)) == PRESENT;
}

QOS_CALL void unmap(const std::uintptr_t page)
{
	std::uint32_t d = 0;
	if (!has_table(page, d)) {
		return;
	}
	store(table(d)[table_index(page)], 0);
	invalidate(page);
}

QOS_CALL bool is_mapped(const std::uintptr_t address)
{
	std::uint32_t d = 0;
	return has_table(address, d) && (table(d)[table_index(address)] & PRESENT) != 0;
}

QOS_CALL Frame frame_at(const std::uintptr_t address)
{
	return is_mapped(address) ? frame_of(table(directory_index(address))[table_index(address)]) : Frame::NONE;
}

QOS_CALL bool is_user_range(const std::uintptr_t address, const std::uint64_t length)
{
	const auto is_in = [address, length](const std::uintptr_t start, const std::uintptr_t end) {
		return address >= start && address <= end && length <= end - address;
	};
#if defined(__x86_64__)
	return is_in(USER_START, USER_END) || is_in(HIGH_USER_START, HIGH_USER_END);
#else
	return is_in(USER_START, USER_END);
#endif
}

QOS_CALL bool user_readable(const std::uintptr_t address, const std::uint32_t length)
{
	return user_pages_have(address, length, PRESENT | USER);
}

QOS_CALL bool user_writable(const std::uintptr_t address, const std::uint32_t length)
{
	return user_pages_have(address, length, PRESENT | USER | WRITABLE);
}

QOS_CALL Frame image_frame(const void *const address)
{
	return frames::frame_at(reinterpret_cast<std::uintptr_t>(address) - KERNEL_BASE);
}

Space kernel_space()
{
#if defined(__x86_64__)
	return frames::low_address(image_frame(&kernel_pml4));
#else
	return PAE ? reinterpret_cast<std::uintptr_t>(&kernel_pdpt) : reinterpret_cast<std::uintptr_t>(&kernel_directories[0]);
#endif
}

Space active_space()
{
	return read_cr3() & CR3_ADDRESS_MASK;
}

QOS_CALL void activate(const Space space)
{
	asm volatile("mov cr3, %0" : : "r"(space) : "memory");	// flushes the TLB (with PAE: reloads the PDPT)
}

QOS_CALL Space create_space()
{
	// the directories, filled through the scratch page: the kernel's
	// entries from the active space, the new space's own recursive entries
	// (in the last directory), nothing else
	Frame directories[DIRECTORIES] = {};
	for (std::uint32_t k = 0; k < DIRECTORIES; ++k) {
		directories[k] = new_table_at_scratch();
		if (directories[k] == Frame::NONE) {
			unmap(SCRATCH_PAGE);
			for (std::uint32_t j = 0; j < k; ++j) {
				frames::free(directories[j]);
			}
			return 0;
		}
		auto *entries = reinterpret_cast<Entry *>(SCRATCH_PAGE);
		for (std::uint32_t i = 0; i < ENTRIES; ++i) {
			const auto index = k * ENTRIES + i;
			if (is_kernel_entry(index)) {
				entries[i] = directory()[index];
			}
		}
		unmap(SCRATCH_PAGE);
	}
#if defined(__x86_64__)
	return finish_space(directories);
#else
	// the recursive entries, once all directories exist
	if (!map(SCRATCH_PAGE, directories[DIRECTORIES - 1], WRITABLE | NO_EXECUTE)) {
		for (const auto frame : directories) {
			frames::free(frame);
		}
		return 0;
	}
	auto *last = reinterpret_cast<Entry *>(SCRATCH_PAGE);
	for (std::uint32_t k = 0; k < DIRECTORIES; ++k) {
		last[RECURSIVE_FIRST - (DIRECTORIES - 1) * ENTRIES + k] = make_entry(directories[k], WRITABLE);
	}
	unmap(SCRATCH_PAGE);
	if constexpr (!PAE) {
		return frames::low_address(directories[0]);
	}
	// with PAE, CR3 points to the PDPT: a frame of its own (4 entries used)
	const auto pdpt = new_table_at_scratch();
	if (pdpt == Frame::NONE) {
		unmap(SCRATCH_PAGE);
		for (const auto frame : directories) {
			frames::free(frame);
		}
		return 0;
	}
	auto *pointers = reinterpret_cast<std::uint64_t *>(SCRATCH_PAGE);
	for (std::uint32_t k = 0; k < DIRECTORIES; ++k) {
		pointers[k] = static_cast<std::uint64_t>(directories[k]) * PAGE_SIZE | PRESENT;
	}
	unmap(SCRATCH_PAGE);
	return frames::low_address(pdpt);
#endif
}

QOS_CALL PageCounts count_user_pages(const Space space, const std::uintptr_t start, const std::uintptr_t end)
{
	PageCounts counts{};
	const Space previous = active_space();
	if (space != previous) {
		activate(space);
	}
	for (const auto &range : USER_RANGES) {
		// the part of [start, end) in this range, by tables
		if (start >= covered_from(range.end) || end <= covered_from(range.first)) {
			continue;
		}
		const auto first = start / TABLE_COVERS > range.first ? directory_index(start) : range.first;
		const auto last_end = end > covered_from(range.end) ? range.end : directory_index(end + TABLE_COVERS - 1);
		for (auto d = next_table(first, last_end); d < last_end; d = next_table(d + 1, last_end)) {
			if (is_kernel_entry(d)) {
				continue;
			}
			for (std::uint32_t t = 0; t < ENTRIES; ++t) {
				const auto page = covered_from(d) + std::uintptr_t{t} * PAGE_SIZE;
				const auto entry = table(d)[t];
				if (page < (start & ADDRESS_MASK) || page >= end || (entry & PRESENT) == 0) {
					continue;
				}
				++((entry & SHARED) != 0 ? counts.shared : counts.own);
			}
		}
	}
	if (space != previous) {
		activate(previous);
	}
	return counts;
}

QOS_CALL void for_each_page(const Space space, const VisitPage visit, void *const context)
{
	const Space previous = active_space();
	if (space != previous) {
		activate(space);
	}
	for (const auto &range : PAGE_RANGES) {
		for (auto d = next_table(range.first, range.end); d < range.end; d = next_table(d + 1, range.end)) {
			const auto directory_entry = directory()[d];
			if ((directory_entry & LARGE_PAGE) != 0) {	// one entry for a whole table's pages
				for (std::uint32_t t = 0; t < ENTRIES; ++t) {
					visit(covered_from(d) + std::uintptr_t{t} * PAGE_SIZE, frames::after(frame_of(directory_entry), t),
						flags_of(directory_entry & ~LARGE_PAGE), context);
				}
				continue;
			}
			for (std::uint32_t t = 0; t < ENTRIES; ++t) {
				const auto entry = table(d)[t];
				if ((entry & PRESENT) != 0) {
					visit(covered_from(d) + std::uintptr_t{t} * PAGE_SIZE, frame_of(entry), flags_of(entry), context);
				}
			}
		}
	}
	if (space != previous) {
		activate(previous);
	}
}

QOS_CALL UserPages count_user_pages()
{
	UserPages pages{0, 0};
	for_each_user_table([&pages](const std::uint32_t d) {
		for (std::uint32_t t = 0; t < ENTRIES; ++t) {
			const auto entry = table(d)[t];
			if ((entry & PRESENT) != 0) {
				++((entry & SHARED) != 0 ? pages.shared : pages.own);
			}
		}
	});
	return pages;
}

QOS_CALL bool copy_user_pages(const Space copy, const bool keeps_writable_code)
{
	// some at a time: copied with the active space, then mapped in copy
	struct Copied {
		std::uintptr_t page;
		Frame frame;
		std::uint32_t flags;
	};
	constexpr std::uint32_t AT_ONCE = 64;
	Copied copied[AT_ONCE];
	std::uint32_t count = 0;
	const auto original = active_space();
	const auto map_copied = [&] {
		unmap(SCRATCH_PAGE);
		activate(copy);
		std::uint32_t done = 0;
		while (done < count && map(copied[done].page, copied[done].frame, copied[done].flags)) {
			++done;
		}
		activate(original);
		const bool all = done == count;
		for (; done < count; ++done) {	// nobody's yet
			if ((copied[done].flags & SHARED) == 0) {
				frames::free(copied[done].frame);
			}
		}
		count = 0;
		return all;
	};
	bool is_copied = true;
	for_each_user_table([&](const std::uint32_t d) {
		for (std::uint32_t t = 0; t < ENTRIES && is_copied; ++t) {
			const auto entry = table(d)[t];
			if ((entry & PRESENT) == 0) {
				continue;
			}
			const auto page = covered_from(d) + std::uintptr_t{t} * PAGE_SIZE;
			auto flags = (static_cast<std::uint32_t>(entry) & (WRITABLE | USER | SHARED | BY_PROGRAM))
				| ((entry & ENTRY_NO_EXECUTE) != 0 ? NO_EXECUTE : 0);
			if (!keeps_writable_code && (flags & (WRITABLE | BY_PROGRAM)) == (WRITABLE | BY_PROGRAM)) {
				flags |= NO_EXECUTE;
			}
			auto frame = frame_of(entry);
			if ((flags & SHARED) == 0) {
				frame = frames::allocate();
				if (frame == Frame::NONE) {
					map_copied();
					is_copied = false;
					return;
				}
				map(SCRATCH_PAGE, frame, WRITABLE | NO_EXECUTE);	// its table is there: can't fail
				memcpy(reinterpret_cast<void *>(SCRATCH_PAGE), reinterpret_cast<const void *>(page), PAGE_SIZE);
			}
			copied[count++] = {page, frame, flags};
			if (count == AT_ONCE && !map_copied()) {
				is_copied = false;
			}
		}
	});
	return is_copied && map_copied();
}

QOS_CALL void destroy_space(const Space space)
{
	const Space previous = active_space();
	if (space == previous || space == kernel_space()) {
		return;
	}

	// walk it through its own recursive mapping
	activate(space);
	for_each_user_table([](const std::uint32_t d) {
		for (std::uint32_t t = 0; t < ENTRIES; ++t) {
			if ((table(d)[t] & (PRESENT | SHARED)) == PRESENT) {
				frames::free(frame_of(table(d)[t]));
			}
		}
		frames::free(frame_of(directory()[d]));
	});
#if defined(__x86_64__)
	// above 4GB: the directories, and the PDPTs of PML4 entries but the first
	for (std::uint32_t m = 0; m < HIGH_END / DIRECTORIES_PER_MAP_ENTRY; ++m) {
		if ((map_entries()[m] & PRESENT) == 0) {
			continue;
		}
		for (std::uint32_t p = m == 0 ? DIRECTORIES : 0; p < ENTRIES; ++p) {
			if ((pointer_entries()[m * ENTRIES + p] & PRESENT) != 0) {
				frames::free(frame_of(pointer_entries()[m * ENTRIES + p]));
			}
		}
		if (m != 0) {
			frames::free(frame_of(map_entries()[m]));
		}
	}
#endif
	Frame directories[DIRECTORIES];
#if defined(__x86_64__)
	const auto *pdpt_entries = reinterpret_cast<const Entry *>(PAGE_DIRECTORY_POINTERS);
	for (std::uint32_t k = 0; k < DIRECTORIES; ++k) {
		directories[k] = frame_of(pdpt_entries[k]);
	}
	const auto pdpt = frame_of(reinterpret_cast<const Entry *>(PAGE_MAP)[0]);
#else
	for (std::uint32_t k = 0; k < DIRECTORIES; ++k) {
		directories[k] = frame_of(directory()[RECURSIVE_FIRST + k]);
	}
#endif
	activate(previous);
	for (const auto frame : directories) {
		frames::free(frame);
	}
#if defined(__x86_64__)
	frames::free(pdpt);
	frames::free(frames::frame_at(space));	// the PML4
#else
	if constexpr (PAE) {
		frames::free(frames::frame_at(space));	// the PDPT
	}
#endif
}

QOS_CALL std::uint32_t cr4_bits()
{
	return PAE ? CR4_PAE : 0;
}

QOS_CALL bool can_combine_writes()
{
	return cpuid::detect().has_edx(cpuid::EDX_PAT);
}

QOS_CALL void init_attributes()
{
	if (!can_combine_writes()) {
		return;
	}
	constexpr std::uint32_t MSR_PAT = 0x277;	// eight entries of a byte
	constexpr std::uint32_t COMBINING_SHIFT = 4 * 8;	// the entry that COMBINE_WRITES alone chooses
	constexpr std::uint64_t WRITE_COMBINING = 1;
	const auto table = cpuid::read_msr(MSR_PAT);
	// no page uses the entry yet, so no cache or TLB holds anything of it
	cpuid::write_msr(MSR_PAT, (table & ~(std::uint64_t{0xFF} << COMBINING_SHIFT)) | WRITE_COMBINING << COMBINING_SHIFT);
}

QOS_CALL std::uint32_t efer_bits()
{
	constexpr std::uint32_t EFER_LME = 1u << 8;	// long mode, active once paging is on
	return (is_no_execute_on ? cpuid::EFER_NXE : 0) | (LONG_MODE ? EFER_LME : 0);
}

QOS_CALL bool no_execute()
{
	return is_no_execute_on;
}

std::uintptr_t read_cr0()
{
	std::uintptr_t value;
	asm volatile("mov %0, cr0" : "=r"(value));
	return value;
}

std::uintptr_t read_cr3()
{
	std::uintptr_t value;
	asm volatile("mov %0, cr3" : "=r"(value));
	return value;
}

QOS_CALL void init()
{
	if constexpr (PAE) {
		const auto cpu = cpuid::detect();
		is_no_execute_on = cpu.has_ext_edx(cpuid::EXT_EDX_NX);
		if (is_no_execute_on) {
			// before any entry has bit 63: without NXE it is a reserved bit
			cpuid::write_msr(cpuid::MSR_EFER, cpuid::read_msr(cpuid::MSR_EFER) | cpuid::EFER_NXE);
		}
	}

	// Paging is still off here (in long mode on, with the entry's tables:
	// the low 4MB at its own addresses and at KERNEL_BASE). QKernel's pages
	// by their physical addresses:
	const auto read_only_start = reinterpret_cast<std::uintptr_t>(__text_start) - KERNEL_BASE;
	const auto read_only_end = reinterpret_cast<std::uintptr_t>(__rodata_end) - KERNEL_BASE;
	const auto data_start = reinterpret_cast<std::uintptr_t>(__rodata_start) - KERNEL_BASE;	// not code
	const auto data_end = reinterpret_cast<std::uintptr_t>(__bss_end) - KERNEL_BASE;
	const auto directory_entry = [](const std::uint32_t index) -> Entry & {
		return kernel_directories[index / ENTRIES].entries[index % ENTRIES];
	};

	for (std::uint32_t t = 0; t < LOW_TABLES; ++t) {
		for (std::uint32_t i = 0; i < ENTRIES; ++i) {
			const std::uintptr_t page = (t * ENTRIES + i) * PAGE_SIZE;
			// read-only if any byte of the page belongs to .text or .rodata
			// (the linker script starts .data on the next page); not
			// executable if all of it is QKernel's data. The rest of low
			// memory stays executable: the APs' start code runs at 0x8000.
			const bool read_only = page < read_only_end && page + PAGE_SIZE > read_only_start;
			const bool data = page >= data_start && page + PAGE_SIZE <= ((data_end + PAGE_SIZE - 1) & ADDRESS_MASK);
			low_tables[t].entries[i] = make_entry(frames::frame_at(page), (read_only ? 0 : WRITABLE) | (data ? NO_EXECUTE : 0));
		}
		directory_entry(t) = make_entry(frame_of(&low_tables[t]), WRITABLE);
	}
	// the kernel area's page tables exist from the start, so their
	// directory entries never change and can be copied into every space
	// (long mode: they are in the directory of the top 2GB's last GB, which
	// every space shares, below)
	for (std::uint32_t i = 0; i < KERNEL_AREA_TABLES; ++i) {
#if defined(__x86_64__)
		kernel_area_directory.entries[(KERNEL_AREA_START / TABLE_COVERS) % ENTRIES + i] =
			make_entry(frame_of(&kernel_area_tables[i]), WRITABLE);
#else
		directory_entry(directory_index(KERNEL_AREA_START) + i) =
			make_entry(frame_of(&kernel_area_tables[i]), WRITABLE);
#endif
	}
#if defined(__x86_64__)
	// the PDPT over the directories, the PML4 over the PDPT, and the PML4's
	// RECURSIVE_SLOT pointing to itself (recursive mapping)
	for (std::uint32_t k = 0; k < DIRECTORIES; ++k) {
		kernel_pdpt.entries[k] = make_entry(frame_of(&kernel_directories[k]), WRITABLE | USER);
	}
	kernel_pml4.entries[0] = make_entry(frame_of(&kernel_pdpt), WRITABLE | USER);
	kernel_pml4.entries[RECURSIVE_SLOT] = make_entry(frame_of(&kernel_pml4), WRITABLE | NO_EXECUTE);
	// the low 4MB again at KERNEL_BASE, where QKernel runs: the same tables
	for (std::uint32_t t = 0; t < LOW_TABLES; ++t) {
		kernel_high_directory.entries[t] = make_entry(frame_of(&low_tables[t]), WRITABLE);
	}
	kernel_high_pdpt.entries[KERNEL_DIRECTORY] = make_entry(frame_of(&kernel_high_directory), WRITABLE);
	kernel_high_pdpt.entries[KERNEL_AREA_DIRECTORY] = make_entry(frame_of(&kernel_area_directory), WRITABLE);
	kernel_pml4.entries[KERNEL_SLOT] = make_entry(frame_of(&kernel_high_pdpt), WRITABLE);
#else
	// the last entries point to the directories themselves (recursive mapping)
	for (std::uint32_t k = 0; k < DIRECTORIES; ++k) {
		directory_entry(RECURSIVE_FIRST + k) = make_entry(frame_of(&kernel_directories[k]), WRITABLE);
		kernel_pdpt[k] = reinterpret_cast<std::uintptr_t>(&kernel_directories[k]) | PRESENT;
	}
#endif
	// the other entries stay 0: everything else is not present

#if defined(__x86_64__)
	// paging (with PAE, long mode and CR0.WP) is on since QKernel's entry,
	// which can't run 64-bit code without it (Docs/LongMode.md): only the
	// kernel's own tables to take over
	activate(kernel_space());
#else
	asm volatile(
		"mov eax, cr4\n\t"
		"or eax, %1\n\t"
		"mov cr4, eax\n\t"
		"mov cr3, %0\n\t"
		"mov eax, cr0\n\t"
		"or eax, %2\n\t"
		"mov cr0, eax"
		:
		: "r"(kernel_space()), "r"(cr4_bits()), "i"(CR0_PG | CR0_WP)
		: "eax", "memory");
#endif
}

} // namespace qos::paging
