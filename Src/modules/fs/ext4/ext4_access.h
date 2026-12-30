#pragma once
// Who may do what on an ext4 volume: Unix's rules, by a file's mode, owner
// and group (Docs/Ext4.md). Who gets past them is the asker's clearance's,
// not uid 0's.
#include "ext4/ext4_change.h"
#include "ext4/ext4_reader.h"
#include "ext4/ext4_structures.h"

#include <cstdint>
#include <string_view>
#include <vector>

namespace fs::ext4 {

struct Asker {
	bool passes_all;
	std::uint32_t user;
	std::uint32_t group;
	std::vector<std::uint32_t> further_groups;

	bool is_in(std::uint32_t wanted_group) const;
	// Its owner, or one who passes all: may change its mode
	bool has_as_own(const Inode &inode) const;
};

// Bits, as in a mode's last digit
constexpr std::uint32_t MAY_READ = 4;
constexpr std::uint32_t MAY_WRITE = 2;
constexpr std::uint32_t MAY_EXECUTE = 1;	// of a directory: go through it

// Whether asker may do all of wanted. A file without any x bit is nobody's to run
bool allows(const Inode &inode, const Asker &asker, std::uint32_t wanted);

// The same for a file's contents while a program works with it: fs has no
// open files, so the owner always may, as with NFS. A program that makes a
// file with mode 444 can still fill it; opening one asks allows().
bool allows_contents(const Inode &inode, const Asker &asker, std::uint32_t wanted);

// Whether asker may take node's name out of directory (sticky: only its own)
bool allows_removal(const Inode &directory, const Inode &node, const Asker &asker);

// Changes that asker may make: DONE, or why not (NOT_FOUND, REFUSED). What
// else is wrong with them, the change itself finds.
Result may_make(Reader &reader, std::string_view path, const Asker &asker);
Result may_remove(Reader &reader, std::string_view path, const Asker &asker);
Result may_rename(Reader &reader, std::string_view from, std::string_view to, const Asker &asker);

} // namespace fs::ext4
