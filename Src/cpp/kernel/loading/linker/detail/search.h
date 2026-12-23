// Where a library is (search.cpp): the search order of qos/kernel/linker.h,
// for one link
#pragma once

#include "qos/kernel/program.h"

#include <cstdint>
#include <string_view>

namespace qos::linker::detail {

enum class Found { FOUND, MISSING, NO_MEMORY };

class Search {
public:
	// For the program at program_path, reading through files
	Search(const program::Files &files, std::string_view program_path);
	~Search();
	Search(const Search &) = delete;
	Search &operator=(const Search &) = delete;

	// The path of the library name, which the library at needed_by needs
	// (empty: the program does): FOUND with path (on the kernel heap, the
	// caller frees it) and its length
	Found find(std::string_view name, std::string_view needed_by, char *&path, std::uint32_t &length);

private:
	// Whether the file directory/NAME exists (directory: parts joined with
	// '/', empty ones left out); if so path and length are set
	Found try_at(std::string_view first, std::string_view second, std::string_view name, char *&path,
		std::uint32_t &length) const;
	// LIBRARY_PATHS_FILE's text, read the first time it is needed; false if
	// the heap is full (no file: empty)
	bool has_paths_file();

	const program::Files &files_;
	std::string_view program_directory_;
	char *paths_file_ = nullptr;	// on the heap
	std::uint32_t paths_file_length_ = 0;
	bool is_paths_file_read_ = false;
};

} // namespace qos::linker::detail
