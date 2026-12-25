#pragma once
// Memory writable and executable at once, for JIT compilers (V8 in Node):
// only for a program whose file is signed for it (signed_file::WRITABLE_CODE,
// program::Program::may_write_code; Docs/Signing.md). 64-bit only.
//
// PROTECT_PAGES with Protection::WRITABLE_CODE makes a range such memory:
// pages there keep what is in them, those that aren't there come zeroed
// when first touched (V8 asks for 512MB and uses about 1MB). Rights are
// only ever added, so this works with threads without a TLB shootdown: a
// core that still has the old, stricter rights faults, and tries again.
#include "qos/qos.h"

#include <cstdint>

namespace qos::program {
struct Program;	// qos/kernel/program.h
}

namespace qos::writable_code {

// Point the page fault's gate at this part's entry (after idt::init; the
// table is every processor's)
QOS_CALL void init();

// count pages from address, a page's, of the program running here: true if
// they are its writable code now. On its own core.
QOS_CALL bool allow(const program::Program &program, std::uintptr_t address, std::uint32_t count);

// Whether page lies in one of the program's ranges
QOS_CALL bool covers(std::uint32_t program, std::uintptr_t page);

// [start, end) out of the program's ranges (UNMAP_PAGES); its pages are the caller's to unmap
QOS_CALL void forget(std::uint32_t program, std::uintptr_t start, std::uintptr_t end);

// The running program gives the permission up for good: what is in its
// ranges stays, writable only. False, with nothing changed, while it has
// threads (their cores would go on with the old rights).
QOS_CALL bool give_up(program::Program &program);

// The program copy, a copy of original, has its ranges too: after the pages
// were copied, so that every page executable there lies in one (allow()
// notes the range first), for give_up() to find. False if memory runs out.
QOS_CALL bool copy(std::uint32_t original, std::uint32_t copy);

// The program is gone
QOS_CALL void release(std::uint32_t program);

} // namespace qos::writable_code
