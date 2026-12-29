// Where a library is (see search.h)
#include "search.h"

#include "qos/kernel/files.h"
#include "qos/kernel/heap.h"
#include "qos/kernel/linker.h"
#include "qos/memory.h"
#include "qos/modules/fs.h"

#include <cstdint>
#include <string_view>

using namespace std::literals;

namespace qos::linker::detail {

// The directory of path ("data/bin/x": "data/bin"; "x": ""), without a
// leading '/' (paths are from the root either way)
std::string_view directory_of(const std::string_view path)
{
	const auto slash = path.rfind('/');
	auto directory = slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
	while (directory.starts_with('/')) {
		directory.remove_prefix(1);
	}
	return directory;
}

// A line of LIBRARY_PATHS_FILE as a directory: without its comment, the
// spaces around it, a leading or trailing '/'; empty if nothing is left
std::string_view directory_in(std::string_view line)
{
	if (const auto comment = line.find('#'); comment != std::string_view::npos) {
		line = line.substr(0, comment);
	}
	const auto is_blank = [](const char c) { return c == ' ' || c == '\t' || c == '\r' || c == '/'; };
	while (!line.empty() && is_blank(line.front())) {
		line.remove_prefix(1);
	}
	while (!line.empty() && is_blank(line.back())) {
		line.remove_suffix(1);
	}
	return line;
}

Search::Search(const program::Files &files, const std::string_view program_path)
	: files_{files}, program_directory_{directory_of(program_path)}
{
}

Search::~Search()
{
	heap::free(paths_file_);
}

Found Search::try_at(const std::string_view first, const std::string_view second, const std::string_view name,
	char *&path, std::uint32_t &length) const
{
	const std::uint64_t total = first.size() + (first.empty() ? 0 : 1) + second.size() + (second.empty() ? 0 : 1)
		+ name.size();
	if (total > UINT32_MAX) {
		return Found::MISSING;
	}
	auto *const text = static_cast<char *>(heap::allocate(static_cast<std::uint32_t>(total)));
	if (text == nullptr) {
		return Found::NO_MEMORY;
	}
	std::uint32_t at = 0;
	for (const auto part : {first, second}) {
		if (!part.empty()) {
			memcpy(text + at, part.data(), part.size());
			at += static_cast<std::uint32_t>(part.size());
			text[at++] = '/';
		}
	}
	memcpy(text + at, name.data(), name.size());
	if (!files_.exists({text, static_cast<std::size_t>(total)})) {
		heap::free(text);
		return Found::MISSING;
	}
	path = text;
	length = static_cast<std::uint32_t>(total);
	return Found::FOUND;
}

bool Search::has_paths_file()
{
	if (is_paths_file_read_) {
		return true;
	}
	::fs::Entry entry;
	if (files::status(LIBRARY_PATHS_FILE, entry) && entry.type == ::fs::Type::REGULAR && entry.size != 0
		&& entry.size <= files::WHOLE_MAX) {	// (bigger isn't a list of directories)
		const auto size = static_cast<std::uint32_t>(entry.size);
		paths_file_ = static_cast<char *>(heap::allocate(size));
		if (paths_file_ == nullptr) {
			return false;
		}
		const auto read = files::read(LIBRARY_PATHS_FILE, 0, {paths_file_, size});
		paths_file_length_ = read == ::fs::FAILED ? 0 : read;	// unreadable: no directories
	}
	is_paths_file_read_ = true;
	return true;
}

Found Search::find(const std::string_view name, const std::string_view needed_by, char *&path, std::uint32_t &length)
{
	Found found = Found::MISSING;
	const auto is_done = [&found] { return found != Found::MISSING; };
	// 0. a library's own directory
	if (!needed_by.empty()) {
		found = try_at(directory_of(needed_by), {}, name, path, length);
	}
	// 1. the program's directory
	if (!is_done()) {
		found = try_at(program_directory_, {}, name, path, length);
	}
	// 2. ../lib beside a directory named bin
	if (!is_done() && (program_directory_ == "bin"sv || program_directory_.ends_with("/bin"sv))) {
		auto parent = program_directory_.substr(0, program_directory_.size() - 3);
		if (parent.ends_with('/')) {
			parent.remove_suffix(1);
		}
		found = try_at(parent, "lib"sv, name, path, length);
	}
	// 3. lib/ on the QOS volume
	if (!is_done()) {
		found = try_at("lib"sv, {}, name, path, length);
	}
	// 4. LIBRARY_PATHS_FILE's directories
	if (!is_done() && !has_paths_file()) {
		return Found::NO_MEMORY;
	}
	for (std::string_view rest{paths_file_, paths_file_length_}; !is_done() && !rest.empty();) {
		const auto end = rest.find('\n');
		const auto line = rest.substr(0, end);
		rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
		if (const auto directory = directory_in(line); !directory.empty()) {
			found = try_at(directory, {}, name, path, length);
		}
	}
	return found;
}

} // namespace qos::linker::detail
