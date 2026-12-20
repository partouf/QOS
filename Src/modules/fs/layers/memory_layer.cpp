// The memory layer (memory_layer.h): every program's files and
// directories in one list, told apart by program, under one lock of the
// layer's own; an entry's name is its path in the layer ("a/b/c"). The list is
// made at the first create (a program that mounts
// nothing costs nothing). A write that would pass the
// program's or the total limit writes what fits, as a full disk does.
#include "layers/memory_layer.h"

#include "qos/memory.h"
#include "qos/spinlock.h"
#include "qos/modules/uptime.h"

#include <algorithm>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fs::layers::memory::detail {

struct File {
	std::uint32_t program;
	std::string name;	// its path in the layer
	std::vector<char> data;
	bool is_directory = false;
	std::uint32_t modified = 0;	// seconds since 1970 (UTC): made, last written or truncated
	std::uint32_t flags = 0;	// EXECUTABLE, MODULE (chmod +x of a script in /tmp)
};

// A path in the layer: parts of 1 to MEMORY_NAME_LIMIT bytes each, by /
bool is_path(const std::string_view path)
{
	if (path.empty()) {
		return false;
	}
	for (std::string_view rest = path; !rest.empty();) {
		const auto slash = rest.find('/');
		const auto part = rest.substr(0, slash);
		if (part.empty() || part.size() > MEMORY_NAME_LIMIT) {
			return false;
		}
		rest = slash == std::string_view::npos ? std::string_view{} : rest.substr(slash + 1);
		if (slash != std::string_view::npos && rest.empty()) {
			return false;	// a / at the end
		}
	}
	return true;
}

// The directory path is in ("" for the layer's own), and its last part
std::string_view parent_of(const std::string_view path)
{
	const auto slash = path.rfind('/');
	return slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
}
std::string_view last_part(const std::string_view path)
{
	return path.substr(path.rfind('/') + 1);	// (npos + 1: 0)
}

// Whether path lies in directory, at any depth
bool is_below(const std::string_view path, const std::string_view directory)
{
	return path.size() > directory.size() && path.starts_with(directory) && path[directory.size()] == '/';
}

Type type_of(const File &file)
{
	return file.is_directory ? Type::DIRECTORY : Type::REGULAR;
}

Listed listed(const File &file)
{
	auto entry = entry_named(last_part(file.name), type_of(file),
		file.is_directory ? NO_SIZE : static_cast<std::uint32_t>(file.data.size()));
	entry.modified = file.modified;
	entry.flags = file.flags;
	return entry;
}

class MemoryLayer final : public Layer {
public:
	constexpr MemoryLayer() = default;

	bool status(const std::uint32_t program, const std::string_view path, Listed &entry) override
	{
		if (path.empty()) {
			entry = entry_named({}, Type::DIRECTORY, NO_SIZE);
			return true;
		}
		const qos::SpinLock::Hold hold{lock_};
		const auto *file = find(program, path);
		if (file == nullptr) {
			return false;
		}
		entry = listed(*file);
		return true;
	}

	std::uint32_t read(const std::uint32_t program, const std::string_view path, const std::uint32_t offset,
		const std::span<char> buffer) override
	{
		const qos::SpinLock::Hold hold{lock_};
		const auto *file = find(program, path);
		if (file == nullptr || file->is_directory) {
			return NO_SIZE;
		}
		if (offset >= file->data.size()) {
			return 0;
		}
		const auto count = std::min<std::size_t>(buffer.size(), file->data.size() - offset);
		memcpy(buffer.data(), file->data.data() + offset, count);
		return static_cast<std::uint32_t>(count);
	}

	std::uint32_t write(const std::uint32_t program, const std::string_view path, const std::uint32_t offset,
		const std::span<const char> data) override
	{
		const auto now = uptime::utc_seconds();
		const qos::SpinLock::Hold hold{lock_};
		auto *file = find(program, path);
		if (file == nullptr || file->is_directory || offset > file->data.size()) {
			return NO_SIZE;
		}
		const std::size_t end = std::size_t{offset} + data.size();
		const std::size_t growth = end > file->data.size() ? end - file->data.size() : 0;
		const std::size_t room = std::min<std::size_t>(MEMORY_LIMIT - used_by(program), MEMORY_TOTAL_LIMIT - total_);
		const std::size_t count = data.size() - (growth > room ? growth - room : 0);
		if (offset + count > file->data.size()) {
			total_ += static_cast<std::uint32_t>(offset + count - file->data.size());
			file->data.resize(offset + count);
		}
		memcpy(file->data.data() + offset, data.data(), count);
		file->modified = now;
		return static_cast<std::uint32_t>(count);
	}

	bool make_directory(const std::uint32_t program, const std::string_view path) override
	{
		return add(program, path, true);
	}

	bool create(const std::uint32_t program, const std::string_view path) override
	{
		return add(program, path, false);
	}

	bool truncate(const std::uint32_t program, const std::string_view path, const std::uint32_t size) override
	{
		const auto now = uptime::utc_seconds();
		const qos::SpinLock::Hold hold{lock_};
		auto *file = find(program, path);
		if (file == nullptr || file->is_directory || size > file->data.size()) {
			return false;
		}
		total_ -= static_cast<std::uint32_t>(file->data.size() - size);
		file->data.resize(size);
		file->modified = now;
		return true;
	}

	// a directory only when nothing is in it (rmdir)
	bool remove(const std::uint32_t program, const std::string_view path) override
	{
		const qos::SpinLock::Hold hold{lock_};
		auto *file = find(program, path);
		if (file == nullptr || (file->is_directory && has_inside(program, path))) {
			return false;
		}
		erase(*file);
		return true;
	}

	// A file over a file, a directory (with what is in it) over an empty
	// one or none; never into itself
	bool rename(const std::uint32_t program, const std::string_view from, const std::string_view to) override
	{
		if (!is_path(to)) {
			return false;
		}
		const qos::SpinLock::Hold hold{lock_};
		const auto *moved = find(program, from);
		if (moved == nullptr || !is_directory(program, parent_of(to)) || is_below(to, from)) {
			return false;
		}
		if (from == to) {
			return true;
		}
		const bool moves_directory = moved->is_directory;
		if (const auto *replaced = find(program, to); replaced != nullptr) {
			if (replaced->is_directory != moves_directory || (moves_directory && has_inside(program, to))) {
				return false;
			}
			erase(*find(program, to));	// moves the entries after it in the list
		}
		const std::string old_name{from};
		for (auto &file : *files_) {
			if (file.program != program) {
				continue;
			}
			if (file.name == old_name) {
				file.name = to;
			} else if (moves_directory && is_below(file.name, old_name)) {
				file.name = std::string{to} + file.name.substr(old_name.size());
			}
		}
		return true;
	}

	bool entry(const std::uint32_t program, const std::string_view directory, const std::uint32_t index,
		Listed &entry) override
	{
		const qos::SpinLock::Hold hold{lock_};
		if (files_ == nullptr || !is_directory(program, directory)) {
			return false;
		}
		std::uint32_t seen = 0;
		for (const auto &file : *files_) {
			if (file.program == program && parent_of(file.name) == directory && seen++ == index) {
				entry = listed(file);
				return true;
			}
		}
		return false;
	}

	std::uint32_t target(std::uint32_t, std::string_view, std::span<char>) override
	{
		return NO_SIZE;	// no links
	}

	bool attach(std::uint32_t) override
	{
		return true;	// files are made as they are created
	}

	bool set_flags(const std::uint32_t program, const std::string_view path, const std::uint32_t flags) override
	{
		if ((flags & ~(EXECUTABLE | MODULE)) != 0) {
			return false;
		}
		const qos::SpinLock::Hold hold{lock_};
		auto *file = find(program, path);
		if (file == nullptr || file->is_directory) {
			return false;
		}
		file->flags = flags;
		return true;
	}

	bool space(const std::uint32_t program, Space &space) override
	{
		const qos::SpinLock::Hold hold{lock_};
		const std::uint32_t free = std::min<std::uint32_t>(MEMORY_LIMIT - used_by(program), MEMORY_TOTAL_LIMIT - total_);
		space = Space{VolumeKind::MEMORY, 1, MEMORY_LIMIT, free};
		return true;
	}

	void forget(const std::uint32_t program) override
	{
		const qos::SpinLock::Hold hold{lock_};
		if (files_ == nullptr) {
			return;
		}
		for (const auto &file : *files_) {
			if (file.program == program) {
				total_ -= static_cast<std::uint32_t>(file.data.size());
			}
		}
		std::erase_if(*files_, [program](const File &file) { return file.program == program; });
	}

private:
	// A new file or directory at path, in a directory there is
	bool add(const std::uint32_t program, const std::string_view path, const bool is_directory_wanted)
	{
		if (!is_path(path)) {
			return false;
		}
		const auto now = uptime::utc_seconds();
		const qos::SpinLock::Hold hold{lock_};
		if (files_ == nullptr) {
			files_ = new std::vector<File>;
		}
		if (find(program, path) != nullptr || !is_directory(program, parent_of(path))) {
			return false;
		}
		files_->push_back(File{program, std::string{path}, {}, is_directory_wanted, now});
		return true;
	}

	// The lock is held: whether path is a directory ("": the layer's own)
	bool is_directory(const std::uint32_t program, const std::string_view path)
	{
		if (path.empty()) {
			return true;
		}
		const auto *file = find(program, path);
		return file != nullptr && file->is_directory;
	}

	// The lock is held: whether anything lies in the directory at path
	bool has_inside(const std::uint32_t program, const std::string_view path) const
	{
		return files_ != nullptr && std::ranges::any_of(*files_, [program, path](const File &file) {
			return file.program == program && parent_of(file.name) == path;
		});
	}

	// The lock is held
	File *find(const std::uint32_t program, const std::string_view name)
	{
		if (files_ == nullptr) {
			return nullptr;
		}
		const auto found = std::ranges::find_if(*files_,
			[program, name](const File &file) { return file.program == program && file.name == name; });
		return found == files_->end() ? nullptr : &*found;
	}

	// The lock is held
	std::uint32_t used_by(const std::uint32_t program) const
	{
		if (files_ == nullptr) {
			return 0;	// nothing was ever made (statfs of /tmp first thing)
		}
		std::size_t used = 0;
		for (const auto &file : *files_) {
			used += file.program == program ? file.data.size() : 0;
		}
		return static_cast<std::uint32_t>(used);
	}

	// The lock is held
	void erase(File &file)
	{
		total_ -= static_cast<std::uint32_t>(file.data.size());
		files_->erase(files_->begin() + (&file - files_->data()));
	}

	qos::SpinLock lock_;
	std::vector<File> *files_ = nullptr;	// made at the first create, never freed
	std::uint32_t total_ = 0;		// bytes of every program's files
};

constinit MemoryLayer layer;

} // namespace fs::layers::memory::detail

namespace fs::layers {

Layer &memory_layer()
{
	return memory::detail::layer;
}

} // namespace fs::layers
