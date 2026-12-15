#pragma once

// Shared libraries for programs (QKernel, Src/cpp/kernel/linker.cpp): the
// dynamic linking of a program that program::load() has mapped. QKernel
// loads, maps and relocates; it never runs any of it (no .init code, no
// ifunc resolvers): the program's _start runs the libraries' init arrays
// (qos/abi/arguments.h, Library).
//
//   - Which: every DT_NEEDED name with ".so" in it is a library, the file
//     lib/NAME (and so on for the libraries' own); a bare name is a
//     module's import library (Output/libfs.so: "fs"), whose exports are
//     bound as before. A library is known by that path: another path is
//     another library, even with the same file in it.
//   - Where: each path gets its place in [LIBRARY_START, LIBRARY_END) the
//     first time it is loaded, the same in every program after that.
//   - Shared: while programs use a library, QKernel keeps it as it was
//     loaded first (a snapshot: the file isn't read again). Its code and
//     read-only pages are mapped SHARED into every program that uses it
//     (one copy in memory); its writable pages are copied from the
//     snapshot (before relocation) into pages of each program's own and
//     relocated there. When the last of them ends (release), the snapshot
//     goes; the next program reads the file again. Relocations into
//     read-only pages, and segments both writable and executable, are
//     refused (the shared pages are the same in every program). At most
//     MAX_LIBRARY_PAGES pages (4MB) per library.
//   - How: position-independent ELF (ET_DYN, linked with QOS's toolchain:
//     -shared, a sysv DT_HASH, -z now), every PT_LOAD on pages of its own;
//     code read + execute, everything else NO_EXECUTE, read-only data and
//     PT_GNU_RELRO read-only after the relocations.
//   - Relocations: R_386_RELATIVE, R_386_32, R_386_GLOB_DAT,
//     R_386_JUMP_SLOT, and in the program R_386_COPY (a library's
//     variable it uses: copied into the program's .bss, which the
//     libraries then use too). Anything else (TLS, ifunc, DT_TEXTREL,
//     DT_RELA, DT_INIT / DT_FINI, a library's DT_PREINIT_ARRAY) refuses
//     the program.
//   - Symbols: looked up in the program first, then in the libraries in
//     the order they were loaded (breadth first), then among the module
//     exports for programs (a trampoline). So a library takes its C
//     library from the program, which links it statically and exports it:
//     one heap, one errno. An undefined weak symbol becomes 0.
//
// Locking: the places (paths, addresses, snapshots, how many programs use
// each) are shared by all programs, under a lock of their own, held only
// for short updates. A place is UNUSED, LOADING (one link makes its
// snapshot; another that wants it waits), RESIDENT (a program that maps it
// holds it, so its snapshot can't go meanwhile) or FREEING (its last user
// went). The rest of a link is on the stack of its call. Loading still
// happens on the boot processor only (programs::run): copying the
// templates uses SCRATCH_PAGE, which is the boot processor's
// (qos/kernel/paging.h).

#include "qos/qos.h"
#include "qos/abi/arguments.h"
#include "qos/kernel/elf.h"
#include "qos/kernel/program.h"

#include <cstdint>
#include <string_view>

namespace qos::linker {

constexpr std::string_view LIBRARY_DIRECTORY = "lib/";

constexpr std::uint32_t MAX_LIBRARY_PAGES = 1024;

// What link() found: the libraries, in the order their constructors run,
// and which places (library paths) the program now holds
struct Linked {
	std::uint32_t count;
	arguments::Library libraries[arguments::MAX_LIBRARIES];
	std::uint8_t places[arguments::MAX_LIBRARIES];
};

// With the program's segments (headers, count of them) mapped in the
// active space: load the libraries it needs through files, relocate them
// and the program, bind every import. False (failure says why, when it
// can) if a library is missing or invalid, an import has no definition,
// a relocation is refused or memory runs out; what was mapped is freed
// with the space.
QOS_CALL bool link(const program::Files &files, const elf::ProgramHeader *headers, std::uint32_t count, Linked &linked,
	program::Failure &failure);

// A program that held these places (Linked::places) is gone: the last
// one to go frees a library's snapshot
// One user more of each of these libraries: a copy of a program that uses
// them (program::copy)
QOS_CALL void retain(const std::uint8_t *held, std::uint32_t count);

QOS_CALL void release(const std::uint8_t *places, std::uint32_t count);

} // namespace qos::linker
