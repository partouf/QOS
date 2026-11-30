// Paging (see qos/paging.h)
#include "qos/paging.h"
#include "qos/kernel_layout.h"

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

} // namespace qos::paging::detail

using namespace qos::paging::detail;

namespace qos::paging {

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
	// entries 1..1023 stay 0: everything from 4MB up is not present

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
