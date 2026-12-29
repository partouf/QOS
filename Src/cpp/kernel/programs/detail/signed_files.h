// The files of a program that runs with clearance 2 or lower and of its
// libraries, read with their signatures checked (signed_files.cpp;
// qos/kernel/signatures.h, Docs/Signing.md)
#pragma once

#include "qos/kernel/program.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace qos::programs::detail {

// Over another Files (the disk): the first time a file is asked for, its
// trailer and block table are read and the signature checked; from then
// on its size is its content's, and every read is done in whole blocks,
// each checked against the table before its bytes are handed on (the
// bytes checked are the bytes used: nothing can change the file between
// the check and the load). A file that isn't validly signed is refused on
// a release image (size and read fail, has_refused), read unchecked after
// a warning on a development one. On the boot processor, for one load.
//
// For a program of clearance 3 or more, whose files needn't be signed, only
// its libraries (every file but the program's own, unless that is signed
// with a permission) are checked, if they are signed, and nothing is refused or
// printed: a library's snapshot is shared with the privileged programs
// started after it (qos/kernel/linker.h), which may use it only if it was
// checked, whoever loaded it first.
class SignedFiles final : public program::Files {
public:
	enum class Need : std::uint8_t {
		SIGNED,			// clearances 0-2: every file
		LIBRARIES_IF_SIGNED,	// clearances 3-9
	};
	// program_path: the program's own file (the rest are its libraries)
	SignedFiles(const program::Files &disk, Need need, std::string_view program_path);
	~SignedFiles();
	SignedFiles(const SignedFiles &) = delete;
	SignedFiles &operator=(const SignedFiles &) = delete;

	bool exists(std::string_view path) const override;
	bool size(std::string_view path, std::uint32_t &size) const override;
	bool read(std::string_view path, std::uint32_t offset, std::span<char> into) const override;
	bool is_checked(std::string_view path) const override;
	bool may_share_unchecked(std::string_view path) const override;
	bool has_refused() const override;
	bool allows_writable_code() const override;

private:
	// A file this load has asked for
	struct Opened {
		char *path;	// on the heap
		std::uint32_t path_length;
		std::uint32_t size;	// what the loaders see: the content's size
		std::uint8_t *table;	// the checked block table (on the heap); nullptr when reads aren't checked
		bool is_refused;
		std::uint32_t permissions;	// of a valid signature (signed_file::WRITABLE_CODE)
	};

	// The file's entry, opened (and its signature checked) the first
	// time; nullptr if there is no such file or no memory
	Opened *opened(std::string_view path) const;
	Opened *open(std::string_view path) const;
	// Read [offset, offset + into.size()) of a checked file in whole blocks
	bool read_checked(Opened &file, std::uint32_t offset, std::span<char> into) const;
	// A block didn't match its hash: refused, or read unchecked from now on
	bool block_changed(Opened &file) const;

	const program::Files &disk_;
	Need need_;
	std::string_view program_path_;
	mutable Opened *files_ = nullptr;	// on the heap
	mutable std::uint32_t count_ = 0;
	mutable std::uint32_t room_ = 0;
	mutable std::uint8_t *block_ = nullptr;	// one block, for reads that don't cover it whole
	mutable bool has_refused_ = false;
	mutable bool has_shared_unchecked_ = false;
};

} // namespace qos::programs::detail
