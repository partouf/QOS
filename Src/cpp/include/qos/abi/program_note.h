#pragma once

// What makes an ELF file a QOS program: an ELF note in a PT_NOTE segment of
// its own, which Src/user/user.ld puts into every program (readelf -n
// shows it). QKernel (program::load) runs only programs that have it, with
// its own system call version (qos/abi/syscall.h, VERSION). It says what the
// file is, not who made it: anyone can write one. Plain C++; user.ld has
// the same bytes, keep them in sync.

#include <cstdint>

namespace qos::program_note {

constexpr char OWNER[4] = {'Q', 'O', 'S', '\0'};
constexpr std::uint32_t TYPE_PROGRAM = 1;

// A later QOS may add fields at the end (description_size grows)
struct Note {
	std::uint32_t owner_size;	// sizeof(OWNER)
	std::uint32_t description_size;	// what follows owner: at least 4
	std::uint32_t type;		// TYPE_PROGRAM
	char owner[4];			// OWNER
	std::uint32_t system_calls;	// the syscall::VERSION it was built for
};
static_assert(sizeof(Note) == 20);

} // namespace qos::program_note
