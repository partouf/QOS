#pragma once

// Whose program an ELF file is (QKernel, Src/cpp/kernel/programs/program_identity.cpp),
// by what it says itself: program::load() runs QOS's, and names the others.
//
// A Linux program says so in one of three ways: its dynamic loader
// (PT_INTERP: /lib/ld-linux.so.2, /lib/ld-musl-i386.so.1), glibc's note with
// the kernel it needs (owner GNU, the ABI tag; static programs have it too),
// or the OS/ABI byte of the ELF header (3, for GNU extensions). A static
// program of another C library (musl) may say nothing: UNKNOWN.

#include "qos/qos.h"
#include "qos/kernel/elf.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace qos::program {

class Files;	// qos/kernel/program.h

enum class Identity : std::uint8_t {
	QOS,			// QOS's note, with QKernel's system call version (qos/abi/program_note.h)
	OTHER_SYSTEM_CALLS,	// QOS's note, with another version
	LINUX,
	OTHER_PROCESSOR,	// not for QKernel's (x86-64 or i386), whoever's it is
	UNKNOWN,		// it doesn't say
};

// read_failed is set if the parts of the file its headers name can't be read
QOS_CALL Identity identify(const Files &files, std::string_view path, const elf::Header &header,
	std::span<const elf::ProgramHeader> headers, bool &read_failed);

} // namespace qos::program
