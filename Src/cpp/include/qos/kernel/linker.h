#pragma once

// Shared libraries for programs (QKernel, Src/cpp/kernel/loading/linker/): the
// dynamic linking of a program that program::load() has mapped. QKernel
// loads, maps and relocates; it never runs any of it (no .init code, no
// ifunc resolvers): the program's _start runs the libraries' init arrays
// (qos/abi/arguments.h, Library).
//
//   - Which: every DT_NEEDED name with ".so" in it is a library (libz.so,
//     libssl.so.3); a bare name is a module's import library
//     (Output/libfs.so: "fs"), whose exports are bound as before. A name
//     already loaded in this link is that library again; else the file
//     is the first that exists of (the search, detail/search.h):
//       0. for a library's own DT_NEEDED: the library's directory
//          (priority to a package's own lib/ directory);
//       1. the program's directory (data/bin/foo: data/bin/NAME);
//       2. if that directory is named bin, ../lib (data/pkg/x/bin/x:
//          data/pkg/x/lib/NAME; bin/ls: lib/NAME);
//       3. lib/NAME (the QOS volume);
//       4. each directory of LIBRARY_PATHS_FILE, in its order (read once
//          per link, and only when 0-3 had nothing).
//     A library is known by the path it was found at: another path is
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
//     refused (the shared pages are the same in every program). A library
//     may be as large as the room left in the library area.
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
// each; a table that grows, one place per library path loaded since boot,
// never moved or freed) are shared by all programs, under a lock of their
// own, held only for short updates. A place is UNUSED, LOADING (one link makes its
// snapshot; another that wants it waits), RESIDENT (a program that maps it
// holds it, so its snapshot can't go meanwhile) or FREEING (its last user
// went). The rest of a link is its call's (on the stack and the kernel heap). Loading still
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
// Directories searched last, one per line ('#' starts a comment); read
// through the module fs at each link that needs it (Docs/SharedLibraries.md)
constexpr std::string_view LIBRARY_PATHS_FILE = "etc/libpaths";

namespace detail {
struct Place;	// a library path's place (detail/places.h)
}

// What link() found, one block on the kernel heap (link() makes it,
// release() frees it): the libraries in the order their constructors run,
// and the places (library paths) the program holds, count of each
struct Linked {
	std::uint32_t count;
	arguments::Library *libraries;
	detail::Place **places;
};

// With the program's segments (headers, count of them) mapped in the
// active space: load the libraries the program at path needs through
// files, relocate them and the program, bind every import. linked: what
// the program holds, nullptr if it uses no library. False (failure says
// why, when it can) if a library is missing or invalid, an import has no
// definition, a relocation is refused or memory runs out; what was mapped
// is freed with the space, and linked is nullptr.
QOS_CALL bool link(const program::Files &files, std::string_view path, const elf::ProgramHeader *headers,
	std::uint32_t count, Linked *&linked, program::Failure &failure);

// One user more of each library of held, for a copy of a program that
// uses them (program::copy): copy is the copy's own Linked (nullptr if
// held is). False if the heap is full (nothing changed).
QOS_CALL bool retain(const Linked *held, Linked *&copy);

// A program that held these libraries is gone (nullptr: none): the last
// one to go frees a library's snapshot; linked is freed
QOS_CALL void release(Linked *linked);

} // namespace qos::linker
