// Memory writable and executable at once (see qos/kernel/writable_code.h)
#include "qos/kernel/writable_code.h"

#include "qos/idt.h"
#include "qos/kernel/forwarded_calls.h"
#include "qos/kernel/frames.h"
#include "qos/kernel/growing_table.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/program.h"
#include "qos/kernel/threads.h"
#include "qos/kernel/usermode.h"
#include "qos/memory.h"
#include "qos/spinlock.h"

#include <algorithm>
#include <cstdint>

#if defined(__x86_64__)
extern "C" char PAGE_FAULT_ENTRY[];	// page_fault.inc
#endif

namespace qos::writable_code::detail {

constexpr std::uint32_t RIGHTS = paging::USER | paging::WRITABLE | paging::BY_PROGRAM;	// and executable
constexpr std::uintptr_t SUPPLIED_AT_ONCE = 16 * std::uintptr_t{paging::PAGE_SIZE};

struct Range {
	std::uint32_t program;	// 0: a free entry
	std::uintptr_t start;
	std::uintptr_t end;
};
constinit GrowingTable<Range> ranges;
constinit SpinLock lock;	// ranges' entries

// The program's range around address, copied; program 0 if none
Range range_around(const std::uint32_t program, const std::uintptr_t address)
{
	const SpinLock::Hold hold{lock};
	for (const auto &range : ranges) {
		if (range.program == program && range.start <= address && address < range.end) {
			return range;
		}
	}
	return Range{};
}

bool add(const Range &added)
{
	{
		const SpinLock::Hold hold{lock};
		for (auto &range : ranges) {
			if (range.program == 0) {
				range = added;
				return true;
			}
		}
	}
	auto *const made = ranges.make();
	if (made == nullptr) {
		return false;
	}
	made->item = added;
	const SpinLock::Hold hold{lock};
	ranges.append(*made);
	return true;
}

// On the boot processor, as the program (its space active): the missing
// pages of [start, end), zeroed before they are there: the program's other
// threads may use them at once
struct Wanted {
	std::uintptr_t start;
	std::uintptr_t end;
	std::uintptr_t page;	// the one that must be there
};
QOS_CALL std::uint32_t supply(void *const argument)
{
	const auto &wanted = *static_cast<const Wanted *>(argument);
	for (auto page = wanted.start; page < wanted.end; page += paging::PAGE_SIZE) {
		if (paging::is_mapped(page)) {
			continue;
		}
		const auto frame = frames::allocate();
		if (frame == frames::Frame::NONE) {
			break;
		}
		paging::map(paging::SCRATCH_PAGE, frame, paging::WRITABLE | paging::NO_EXECUTE);	// its table is there: can't fail
		memset(reinterpret_cast<void *>(paging::SCRATCH_PAGE), 0, paging::PAGE_SIZE);
		paging::unmap(paging::SCRATCH_PAGE);
		if (!paging::map(page, frame, RIGHTS)) {
			frames::free(frame);
			break;
		}
	}
	return paging::is_mapped(wanted.page) ? 1 : 0;
}

// Whether the program may go on after its page fault at address: the page
// is there now, or was, with the rights the access needs
bool resolve(const std::uintptr_t address, const std::uint64_t error)
{
	constexpr std::uint64_t PRESENT = 1u << 0;
	constexpr std::uint64_t WRITE = 1u << 1;
	constexpr std::uint64_t USER = 1u << 2;
	constexpr std::uint64_t FETCH = 1u << 4;
	const auto *const program = program::current();
	if (program == nullptr || !program->may_write_code || (error & ~(PRESENT | WRITE | USER | FETCH)) != 0) {
		return false;
	}
	const auto range = range_around(program->number, address);
	if (range.program == 0) {
		return false;
	}
	const auto page = address & ~std::uintptr_t{paging::PAGE_SIZE - 1};
	if (paging::is_mapped(page)) {
		return ((error & WRITE) == 0 || paging::has_flags(page, paging::WRITABLE))
			&& ((error & FETCH) == 0 || paging::is_executable(page));
	}
	const auto first = address & ~(SUPPLIED_AT_ONCE - 1);
	Wanted wanted{std::max(first, range.start), std::min(first + SUPPLIED_AT_ONCE, range.end), page};
	return forwarded_calls::call(supply, &wanted) != 0;
}

} // namespace qos::writable_code::detail

namespace qos::writable_code {

QOS_CALL void init()
{
#if defined(__x86_64__)
	constexpr std::uint8_t PAGE_FAULT = 14;
	idt::set_gate(PAGE_FAULT, PAGE_FAULT_ENTRY, 0);
#endif
}

QOS_CALL bool allow(const program::Program &program, const std::uintptr_t address, const std::uint32_t count)
{
	if (!paging::LONG_MODE || !program.may_write_code) {
		return false;
	}
	const auto end = address + std::uintptr_t{count} * paging::PAGE_SIZE;
	for (auto page = address; page < end; page += paging::PAGE_SIZE) {
		if (paging::is_mapped(page)
			&& (!paging::has_flags(page, paging::USER | paging::BY_PROGRAM) || paging::has_flags(page, paging::SHARED))) {
			return false;
		}
	}
	const auto around = detail::range_around(program.number, address);
	if ((around.program == 0 || around.end < end) && !detail::add({program.number, address, end})) {
		return false;
	}
	for (auto page = address; page < end; page += paging::PAGE_SIZE) {
		if (const auto frame = paging::frame_at(page); frame != frames::Frame::NONE) {
			paging::map(page, frame, detail::RIGHTS);
		}
	}
	return true;
}

QOS_CALL bool covers(const std::uint32_t program, const std::uintptr_t page)
{
	return detail::range_around(program, page).program != 0;
}

QOS_CALL void forget(const std::uint32_t program, const std::uintptr_t start, const std::uintptr_t end)
{
	for (;;) {
		detail::Range behind{};	// what is left of a range past end: an entry of its own
		bool has_cut = false;
		{
			const SpinLock::Hold hold{detail::lock};
			for (auto &range : detail::ranges) {
				if (range.program != program || range.start >= end || start >= range.end) {
					continue;
				}
				has_cut = true;
				if (range.end > end && range.start < start) {
					behind = {program, end, range.end};
					range.end = start;
				} else if (range.end > end) {
					range.start = end;
				} else if (range.start < start) {
					range.end = start;
				} else {
					range = detail::Range{};
				}
				break;
			}
		}
		if (!has_cut) {
			return;
		}
		if (behind.program != 0) {
			static_cast<void>(detail::add(behind));	// no memory: its missing pages stay missing
		}
	}
}

QOS_CALL bool give_up(program::Program &program)
{
	if (!program.may_write_code) {
		return true;
	}
	if (threads::has_threads(program)) {
		return false;
	}
	program.may_write_code = false;
	for (const auto &range : detail::ranges) {	// its own change only here: no other thread
		if (range.program != program.number) {
			continue;
		}
		for (auto page = range.start; page < range.end; page += paging::PAGE_SIZE) {
			if (paging::has_flags(page, paging::WRITABLE | paging::BY_PROGRAM)) {
				paging::map(page, paging::frame_at(page), detail::RIGHTS | paging::NO_EXECUTE);
			}
		}
	}
	release(program.number);
	return true;
}

QOS_CALL bool copy(const std::uint32_t original, const std::uint32_t copy)
{
	for (const auto &entry : detail::ranges) {
		detail::Range range;
		{
			const SpinLock::Hold hold{detail::lock};
			range = entry;
		}
		if (range.program == original && !detail::add({copy, range.start, range.end})) {
			release(copy);
			return false;
		}
	}
	return true;
}

QOS_CALL void release(const std::uint32_t program)
{
	const SpinLock::Hold hold{detail::lock};
	for (auto &range : detail::ranges) {
		if (range.program == program) {
			range = detail::Range{};
		}
	}
}

} // namespace qos::writable_code

#if defined(__x86_64__)
// From PAGE_FAULT_ENTRY, interrupts off: whether the program goes on; if
// not, the exception's own stub takes over
QOS_C_CALL bool page_fault_handler(const std::uint64_t error, const std::uint64_t cs)
{
	std::uintptr_t address;
	asm volatile("mov %0, cr2" : "=r"(address));
	constexpr std::uint64_t RING_MASK = 3;
	if ((cs & RING_MASK) != RING_MASK || !qos::writable_code::detail::resolve(address, error)) {
		return false;
	}
	qos::usermode::end_if_asked(static_cast<std::uint32_t>(cs));	// asked meanwhile
	return true;
}
#endif
