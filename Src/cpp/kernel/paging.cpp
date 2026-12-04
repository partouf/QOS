// Paging (see qos/kernel/paging.h)
#include "qos/kernel/paging.h"
#include "qos/kernel/kernel_layout.h"
#include "qos/kernel/frames.h"

#include <cstdint>

// Internal to this file
namespace qos::paging::detail {

using qos::paging::ENTRIES;
using qos::paging::PAGE_SIZE;

// Each table is exactly one page and must start on a page boundary.
// In .bss: zero (= not present) until init() fills them in.
struct alignas(PAGE_SIZE) Table {
	std::uint32_t entries[ENTRIES];
};
static_assert(sizeof(Table) == PAGE_SIZE);

Table page_directory;
Table first_table;	// linear 0 .. 4MB

constexpr std::uint32_t KERNEL_AREA_TABLES =
	(qos::paging::KERNEL_AREA_END - qos::paging::KERNEL_AREA_START) / qos::paging::TABLE_COVERS;
Table kernel_area_tables[KERNEL_AREA_TABLES];	// static: shared by every address space

constexpr std::uint32_t ADDRESS_MASK = ~(PAGE_SIZE - 1);	// top 20 bits of an entry

std::uint32_t directory_index(const std::uintptr_t address) { return address >> 22; }
std::uint32_t table_index(const std::uintptr_t address) { return (address >> 12) & (ENTRIES - 1); }

// Through the recursive mapping (only valid once paging is on)
std::uint32_t *directory() { return reinterpret_cast<std::uint32_t *>(qos::paging::PAGE_DIRECTORY); }
std::uint32_t *table(const std::uint32_t index)
{
	return reinterpret_cast<std::uint32_t *>(qos::paging::PAGE_TABLES + index * PAGE_SIZE);
}

// Forget the cached translation (TLB entry) of one page (invlpg: 486+)
void invalidate(const std::uintptr_t address)
{
	asm volatile("invlpg [%0]" : : "r"(address) : "memory");
}

std::uint32_t read_cr3_raw()
{
	std::uint32_t value;
	asm volatile("mov %0, cr3" : "=r"(value));
	return value;
}

// Directory entries that belong to the kernel's part of every space
bool kernel_entry(const std::uint32_t index)
{
	return index < directory_index(qos::paging::KERNEL_LOW_END)
		|| (index >= directory_index(qos::paging::KERNEL_AREA_START)
			&& index < directory_index(qos::paging::KERNEL_AREA_END))
		|| index == RECURSIVE_ENTRY;
}

// Whether [address, address + length) is in the user range with flags set
// in every page's directory and table entry
bool user_range(const std::uintptr_t address, const std::uint32_t length, const std::uint32_t flags)
{
	const std::uint64_t end = std::uint64_t{address} + length;
	if (address < USER_START || end > USER_END) {
		return false;
	}
	for (std::uint64_t page = address & ADDRESS_MASK; page < end; page += PAGE_SIZE) {
		const auto d = directory_index(static_cast<std::uintptr_t>(page));
		if ((directory()[d] & flags) != flags
			|| (table(d)[table_index(static_cast<std::uintptr_t>(page))] & flags) != flags) {
			return false;
		}
	}
	return true;
}

} // namespace qos::paging::detail

using namespace qos::paging::detail;

namespace qos::paging {

QOS_CALL bool map(const std::uintptr_t page, const std::uintptr_t frame, const std::uint32_t flags)
{
	const auto d = directory_index(page);
	if (d == RECURSIVE_ENTRY) {
		return false;
	}

	if ((directory()[d] & PRESENT) == 0) {
		// no page table for this 4MB yet: take a frame and clear it
		const auto new_table = frames::allocate();
		if (new_table == 0) {
			return false;
		}
		directory()[d] = new_table | PRESENT | WRITABLE | (flags & USER);
		invalidate(reinterpret_cast<std::uintptr_t>(table(d)));	// its recursive address is new
		for (std::uint32_t i = 0; i < ENTRIES; ++i) {
			table(d)[i] = 0;
		}
	}

	table(d)[table_index(page)] = (frame & ADDRESS_MASK) | (flags & ~ADDRESS_MASK) | PRESENT;
	invalidate(page);
	return true;
}

QOS_CALL void unmap(const std::uintptr_t page)
{
	const auto d = directory_index(page);
	if (d == RECURSIVE_ENTRY || (directory()[d] & PRESENT) == 0) {
		return;
	}
	table(d)[table_index(page)] = 0;
	invalidate(page);
}

QOS_CALL bool translate(const std::uintptr_t address, std::uintptr_t &physical)
{
	const auto d = directory_index(address);
	if ((directory()[d] & PRESENT) == 0) {
		return false;
	}
	const auto entry = table(d)[table_index(address)];
	if ((entry & PRESENT) == 0) {
		return false;
	}
	physical = (entry & ADDRESS_MASK) | (address & ~ADDRESS_MASK);
	return true;
}

QOS_CALL bool user_readable(const std::uintptr_t address, const std::uint32_t length)
{
	return user_range(address, length, PRESENT | USER);
}

QOS_CALL bool user_writable(const std::uintptr_t address, const std::uint32_t length)
{
	return user_range(address, length, PRESENT | USER | WRITABLE);
}

Space kernel_space()
{
	return reinterpret_cast<std::uintptr_t>(&page_directory);
}

Space active_space()
{
	return read_cr3_raw() & ADDRESS_MASK;
}

QOS_CALL void activate(const Space space)
{
	asm volatile("mov cr3, %0" : : "r"(space) : "memory");	// flushes the TLB
}

QOS_CALL Space create_space()
{
	const auto frame = frames::allocate();
	if (frame == 0 || !map(SCRATCH_PAGE, frame, WRITABLE)) {
		if (frame != 0) {
			frames::free(frame);
		}
		return 0;
	}
	// fill the new directory through the scratch page: the kernel's
	// entries from the active one, its own recursive entry, nothing else
	auto *entries = reinterpret_cast<std::uint32_t *>(SCRATCH_PAGE);
	for (std::uint32_t i = 0; i < ENTRIES; ++i) {
		entries[i] = kernel_entry(i) ? directory()[i] : 0;
	}
	entries[RECURSIVE_ENTRY] = frame | PRESENT | WRITABLE;
	unmap(SCRATCH_PAGE);
	return frame;
}

QOS_CALL void destroy_space(const Space space)
{
	const Space previous = active_space();
	if (space == previous || space == kernel_space()) {
		return;
	}

	// walk it through its own recursive mapping
	activate(space);
	for (std::uint32_t d = 0; d < RECURSIVE_ENTRY; ++d) {
		if (kernel_entry(d) || (directory()[d] & PRESENT) == 0) {
			continue;
		}
		for (std::uint32_t t = 0; t < ENTRIES; ++t) {
			if ((table(d)[t] & (PRESENT | SHARED)) == PRESENT) {
				frames::free(table(d)[t] & ADDRESS_MASK);
			}
		}
		frames::free(directory()[d] & ADDRESS_MASK);
	}
	activate(previous);
	frames::free(space);
}

std::uint32_t read_cr0()
{
	std::uint32_t value;
	asm volatile("mov %0, cr0" : "=r"(value));
	return value;
}

std::uint32_t read_cr3()
{
	std::uint32_t value;
	asm volatile("mov %0, cr3" : "=r"(value));
	return value;
}

QOS_CALL void init()
{
	// Paging is still off here, so the tables' addresses are physical.
	const auto read_only_start = reinterpret_cast<std::uintptr_t>(__text_start);
	const auto read_only_end = reinterpret_cast<std::uintptr_t>(__rodata_end);

	for (std::uint32_t i = 0; i < ENTRIES; ++i) {
		const std::uint32_t page = i * PAGE_SIZE;
		// read-only if any byte of the page belongs to .text or .rodata
		// (the linker script starts .data on the next page)
		const bool read_only = page < read_only_end && page + PAGE_SIZE > read_only_start;
		first_table.entries[i] = page | PRESENT | (read_only ? 0 : WRITABLE);
	}
	page_directory.entries[0] = reinterpret_cast<std::uintptr_t>(&first_table) | PRESENT | WRITABLE;
	// the kernel area's page tables exist from the start, so their
	// directory entries never change and can be copied into every space
	for (std::uint32_t i = 0; i < KERNEL_AREA_TABLES; ++i) {
		page_directory.entries[directory_index(KERNEL_AREA_START) + i] =
			reinterpret_cast<std::uintptr_t>(&kernel_area_tables[i]) | PRESENT | WRITABLE;
	}
	// the last entry points to the directory itself (recursive mapping)
	page_directory.entries[RECURSIVE_ENTRY] = reinterpret_cast<std::uintptr_t>(&page_directory) | PRESENT | WRITABLE;
	// entries 1..1022 stay 0: everything from 4MB up is not present

	asm volatile(
		"mov cr3, %0\n\t"
		"mov eax, cr0\n\t"
		"or eax, %1\n\t"
		"mov cr0, eax"
		:
		: "r"(&page_directory), "i"(CR0_PG | CR0_WP)
		: "eax", "memory");
}

} // namespace qos::paging
