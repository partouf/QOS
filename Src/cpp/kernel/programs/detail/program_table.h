// The programs started with run(), by entry (not by processor): running,
// ended (the AP is free again, the boot processor hasn't freed the
// memory yet) or finished (only the number, name and exit code are left;
// the entry is reused for a new program when there is no free one, oldest
// first, and a new entry made only when every one runs or waits to be
// freed: qos/kernel/growing_table.h, added to only on the boot processor).
// program_table.cpp.
#pragma once

#include "qos/kernel/growing_table.h"
#include "qos/kernel/program.h"
#include "qos/modules/programs.h"

#include <atomic>
#include <cstdint>
#include <string_view>

namespace qos::programs::detail {

constexpr std::uint32_t MAX_NAME = 48;

enum class ProgramState : std::uint8_t {
	FREE,
	RUNNING,	// on its AP
	ENDED,		// it exited there; its address space waits for free_ended_programs()
	FINISHED,	// memory freed; exit_code is kept
};

struct ProgramEntry {
	program::Program program;
	char name[MAX_NAME];	// its path, copied: the caller's text may be gone when it ends
	std::uint32_t name_length;
	char command[::programs::COMMAND_LENGTH];	// programs::Origin's
	std::uint32_t command_length;
	bool is_copy;
	std::uint32_t cpu;	// where it runs or ran
	std::uint32_t exit_code;
	std::uint32_t started;	// order of start (oldest finished entry is reused first)
	ProgramState state;	// only read and written atomically
	program::Usage usage;	// its CPU time
};

extern GrowingTable<ProgramEntry> entries;

std::atomic_ref<ProgramState> state_of(ProgramEntry &entry);

// The next number in the order of starts (ProgramEntry::started)
std::uint32_t next_start();

// On the boot processor: free the memory of the programs that ended
void free_ended_programs();

// An entry for a new program: a free one, else the oldest finished one,
// else a new one; nullptr if the heap is full. On the boot processor.
ProgramEntry *take_entry();

// The running program with that number, nullptr if there is none
ProgramEntry *running_entry(std::uint32_t number);

// The program and all its threads asked to end (threads::ask_to_end), the
// main thread too: in ring 3 at once, in a call on its way out of it
void ask_to_end(ProgramEntry &entry, std::uint32_t exit_code);

// Whether ancestor started number, or one of the programs it was started
// from (as far as they still run: the chain ends at one that doesn't; it
// ends anyway, a parent's number is always below its child's)
bool is_started_from(std::uint32_t number, std::uint32_t ancestor);

// Whether caller may end number (END): it started it (or one of the
// programs it was started from), or caller is privileged (clearances 0 to 2:
// the system, modules, the daemons) and number's clearance is caller's or a
// less privileged one: a daemon such as probed ends what hangs
bool may_end(std::uint32_t caller, std::uint32_t number);

// text at the end of entry's command, as far as it fits: printable, for
// whoever shows it on a terminal
void add_to_command(ProgramEntry &entry, std::string_view text);

} // namespace qos::programs::detail
