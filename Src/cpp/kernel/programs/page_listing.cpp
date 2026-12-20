// A program's address space as runs of pages (programs::print_pages, see
// qos/kernel/programs.h)
#include "qos/kernel/programs.h"
#include "qos/kernel/frames.h"
#include "qos/kernel/kernel_layout.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/program.h"
#include "qos/kernel/screen.h"
#include "qos/vga.h"
#include "detail/program_table.h"

#include <cstdint>
#include <string_view>

namespace qos::programs::detail {

using namespace std::literals;

// A part of the layout, [start, end)
struct Area {
	std::uintptr_t start;
	std::uintptr_t end;
	std::string_view name;
};

#if defined(__x86_64__)
constexpr std::uint32_t AREA_COUNT = 23;
#else
constexpr std::uint32_t AREA_COUNT = 19;
#endif
constexpr std::uint32_t ADDRESS_DIGITS = sizeof(std::uintptr_t) * 2;
constexpr std::uint32_t FIRST_HIGH_FRAME = 0x100000000ull / frames::FRAME_SIZE;

// Pages next to each other with the same flags in one area, as they are found
struct Run {
	std::uintptr_t start;
	std::uint64_t pages;
	frames::Frame first_frame;
	frames::Frame last_frame;
	std::uint64_t high_frames;	// how many of its frames lie above 4GB
	bool is_contiguous;		// each frame the one after the page before's
	std::uint32_t flags;
	const Area *area;
};

struct Listing {
	Area areas[AREA_COUNT];
	Run run;
	std::uint32_t runs;
	std::uint64_t user_pages;
	std::uint64_t kernel_pages;
};

std::uintptr_t page_end(const char *const address)
{
	return (reinterpret_cast<std::uintptr_t>(address) + paging::PAGE_SIZE - 1) & ~std::uintptr_t{paging::PAGE_SIZE - 1};
}

// program's layout, lowest first, without gaps from 0 to the end of the
// low 4GB (and above 4GB in long mode)
void fill_areas(const program::Program &program, Area (&areas)[AREA_COUNT])
{
	// QKernel where it was loaded: the low 4MB is seen there and (long
	// mode) at paging::KERNEL_BASE, where QKernel runs
	const auto qkernel_start = reinterpret_cast<std::uintptr_t>(__text_start) - paging::KERNEL_BASE;
	const auto qkernel_end = page_end(__bss_end) - paging::KERNEL_BASE;
	const Area layout[AREA_COUNT] = {
#if defined(__x86_64__)
		// the low 4MB is only the kernel's own space's: programs' from USER_START
		{0, paging::USER_START, "below the programs' range (null pointers)"sv},
		{paging::USER_START, paging::USER_START, ""sv},
		{paging::USER_START, paging::USER_START, ""sv},
#else
		{0, qkernel_start, "low memory (BIOS, video, AP start)"sv},
		{qkernel_start, qkernel_end, "QKernel"sv},
		{qkernel_end, paging::KERNEL_LOW_END, "low memory"sv},
#endif
		// (a far program's heap is above 4GB: all of the low range is its own)
		{paging::USER_START, program.heap_start < program::THREAD_STACKS_START ? program.heap_start : program::THREAD_STACKS_START,
			"program (image, MAP_PAGES)"sv},
		{program.heap_start, program.heap_end, "heap"sv},
		{program.heap_end, program::THREAD_STACKS_START, "heap (room)"sv},
		{program::THREAD_STACKS_START, program::THREAD_STACKS_END, "thread stacks"sv},
		{program::LIBRARY_START, program::LIBRARY_END, "libraries"sv},
		{program::LIBRARY_END, program::STACK_TOP, "stack"sv},
		{program::STACK_TOP, paging::USER_END, "trampolines"sv},
		{paging::KERNEL_AREA_START, paging::MODULE_AREA_START, "kernel stacks"sv},
		{paging::MODULE_AREA_START, paging::MODULE_AREA_END, "modules"sv},
		{paging::MODULE_AREA_END, paging::SCRATCH_PAGE + paging::PAGE_SIZE, "APIC registers, scratch page"sv},
		{paging::KERNEL_HEAP_START, paging::KERNEL_HEAP_END, "kernel heap"sv},
		{paging::RAM_DISK_START, paging::RAM_DISK_END, "RAM disk"sv},
		{paging::DEVICE_AREA_START, paging::DEVICE_AREA_END, "device memory"sv},
#if defined(__x86_64__)
		{paging::USER_END, paging::HIGH_USER_START, "above the programs' range"sv},
		{paging::HIGH_USER_START, paging::HIGH_USER_END, "program above 4GB (MAP_PAGES, Linux loader)"sv},
		{paging::HIGH_USER_END, paging::KERNEL_BASE, "upper half"sv},
		{paging::KERNEL_BASE, paging::KERNEL_BASE + qkernel_start, "top 2GB: low memory (BIOS, video, AP start)"sv},
		{paging::KERNEL_BASE + qkernel_start, paging::KERNEL_BASE + qkernel_end, "top 2GB: QKernel"sv},
		{paging::KERNEL_BASE + qkernel_end, paging::KERNEL_BASE + paging::KERNEL_LOW_END, "top 2GB: low memory"sv},
		{paging::KERNEL_BASE + paging::KERNEL_LOW_END, ~std::uintptr_t{0}, "top 2GB"sv},
#else
		{paging::KERNEL_AREA_END, paging::PAGE_TABLES, "above the kernel area"sv},
		{paging::PAGE_TABLES, ~std::uintptr_t{0}, "page tables (recursive)"sv},
		{~std::uintptr_t{0}, ~std::uintptr_t{0}, ""sv},
		{~std::uintptr_t{0}, ~std::uintptr_t{0}, ""sv},
#endif
	};
	for (std::uint32_t i = 0; i < AREA_COUNT; ++i) {
		areas[i] = layout[i];
	}
}

const Area *area_of(const Listing &listing, const std::uintptr_t page)
{
	for (const auto &area : listing.areas) {
		if (page >= area.start && page < area.end) {
			return &area;
		}
	}
	return nullptr;
}

void print_address(const std::uintptr_t address)
{
	vga_print("0x"sv);
	if constexpr (ADDRESS_DIGITS > 8) {
		vga_printhex(static_cast<std::uint32_t>(static_cast<std::uint64_t>(address) >> 32), 8);
	}
	vga_printhex(static_cast<std::uint32_t>(address), 8);
}

void print_count(const std::uint64_t count)
{
	vga_print("0x"sv);
	if (count > 0xFFFFFFFF) {
		vga_printhex(static_cast<std::uint32_t>(count >> 32), 8);
		vga_printhex(static_cast<std::uint32_t>(count), 8);
	} else {
		vga_printhex(static_cast<std::uint32_t>(count), 5);
	}
}

void print_run(const Run &run)
{
	const screen::Line line;
	vga_print("  "sv);
	print_address(run.start);
	vga_print(".."sv);
	print_address(run.start + run.pages * paging::PAGE_SIZE);
	vga_putchar(' ');
	print_count(run.pages);
	vga_print((run.flags & paging::USER) != 0 ? " user   "sv : " kernel "sv);
	vga_print((run.flags & paging::WRITABLE) != 0 ? "rw"sv : "r-"sv);
	vga_print((run.flags & paging::NO_EXECUTE) != 0 ? "-"sv : "x"sv);
	if ((run.flags & paging::BY_PROGRAM) != 0) {
		vga_print(" by-program"sv);
	}
	if ((run.flags & paging::SHARED) != 0) {
		vga_print(" shared"sv);
	}
	if ((run.flags & paging::CACHE_DISABLE) != 0) {
		vga_print(" uncached"sv);
	}
	if ((run.flags & paging::WRITE_THROUGH) != 0) {
		vga_print(" write-through"sv);
	}
	if ((run.flags & paging::COMBINE_WRITES) != 0) {
		vga_print(" write-combining"sv);
	}
	vga_print(" frames 0x"sv);
	vga_printhex(static_cast<std::uint32_t>(run.first_frame), 6);
	if (run.pages > 1) {
		vga_print(run.is_contiguous ? " on"sv : " scattered"sv);
	}
	if (run.high_frames != 0) {
		vga_print(", high "sv);
		print_count(run.high_frames);
	}
	vga_print("  "sv);
	vga_print(run.area != nullptr ? run.area->name : "?"sv);
	vga_putchar('\n');
}

void finish_run(Listing &listing)
{
	if (listing.run.pages == 0) {
		return;
	}
	print_run(listing.run);
	++listing.runs;
	(((listing.run.flags & paging::USER) != 0) ? listing.user_pages : listing.kernel_pages) += listing.run.pages;
}

void visit_page(const std::uintptr_t page, const frames::Frame frame, const std::uint32_t flags, void *const context)
{
	auto &listing = *static_cast<Listing *>(context);
	auto &run = listing.run;
	const auto *area = area_of(listing, page);
	if (run.pages != 0 && flags == run.flags && area == run.area && page == run.start + run.pages * paging::PAGE_SIZE) {
		if (frame != frames::after(run.last_frame, 1)) {
			run.is_contiguous = false;
		}
		++run.pages;
	} else {
		finish_run(listing);
		run = Run{page, 1, frame, frame, 0, true, flags, area};
	}
	run.last_frame = frame;
	run.high_frames += static_cast<std::uint32_t>(frame) >= FIRST_HIGH_FRAME ? 1 : 0;
}

} // namespace qos::programs::detail

namespace qos::programs {

QOS_CALL bool print_pages(std::uint32_t number)
{
	using namespace std::literals;
	if (number == 0) {
		const auto *caller = program::current();
		if (caller == nullptr) {
			return false;
		}
		number = caller->number;
	}
	const auto *entry = detail::running_entry(number);
	if (entry == nullptr) {
		return false;
	}
	detail::Listing listing{};
	detail::fill_areas(entry->program, listing.areas);
	{
		const screen::Line line;
		vga_print("Pages of program 0x"sv);
		vga_printhex(number, 2);
		vga_putchar(' ');
		vga_print(std::string_view{entry->name, entry->name_length});
		vga_print(", space 0x"sv);
		vga_printhex(static_cast<std::uint32_t>(entry->program.space), 8);
		vga_print(": from, to, pages, rights, frames (on: one after another), area"sv);
		vga_putchar('\n');
	}
	paging::for_each_page(entry->program.space, detail::visit_page, &listing);
	detail::finish_run(listing);
	const screen::Line line;
	detail::print_count(listing.runs);
	vga_print(" runs: "sv);
	detail::print_count(listing.user_pages);
	vga_print(" user pages, "sv);
	detail::print_count(listing.kernel_pages);
	vga_print(" kernel pages"sv);
	vga_putchar('\n');
	return true;
}

} // namespace qos::programs
