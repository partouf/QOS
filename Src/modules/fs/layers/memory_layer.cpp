// The memory layer (memory_layer.h): every program's files and
// directories in one list, told apart by program, under one lock of the
// layer's own; an entry's name is its path in the layer ("a/b/c"). The list is
// made at the first create (a program that mounts
// nothing costs nothing). A file's contents are a held block of QKernel's
// (qos/modules/memory.h), made with the file and freed with it; the list
// keeps its token and size. The block's calls rest (the boot processor
// carries them out), so they are made with the lock let go: a file is
// found again by its token afterwards, and one removed meanwhile has no
// block any more (its calls answer 0). A write past what the program may
// hold writes what fits, as a full disk does.
#include "layers/memory_layer.h"

#include "qos/spinlock.h"
#include "qos/modules/memory.h"
#include "qos/modules/uptime.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fs::layers::memory::detail {

struct File {
	std::uint32_t program;
	std::string name;	// its path in the layer
	std::uint32_t token = 0;	// its held block (0: a directory)
	std::uint32_t size = 0;	// bytes written into the block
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
		file.is_directory ? NO_SIZE : file.size);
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

	std::uint32_t read(const std::uint32_t program, const std::string_view path, const std::uint64_t offset,
		const std::span<char> buffer) override
	{
		std::uint32_t token;
		std::uint32_t size;
		{
			const qos::SpinLock::Hold hold{lock_};
			const auto *file = find(program, path);
			if (file == nullptr || file->is_directory) {
				return FAILED;
			}
			token = file->token;
			size = file->size;
		}
		if (offset >= size) {
			return 0;
		}
		return ::memory::read_held(token, static_cast<std::uint32_t>(offset), buffer.first(std::min<std::size_t>(buffer.size(), size - offset)));
	}

	std::uint32_t write(const std::uint32_t program, const std::string_view path, const std::uint64_t offset,
		const std::span<const char> data) override
	{
		std::uint32_t token;
		{
			const qos::SpinLock::Hold hold{lock_};
			const auto *file = find(program, path);
			if (file == nullptr || file->is_directory || offset > file->size) {
				return FAILED;
			}
			token = file->token;
		}
		// a block's size is 32 bits
		const auto from = static_cast<std::uint32_t>(offset);
		const auto count = std::min<std::size_t>(data.size(), std::numeric_limits<std::uint32_t>::max() - from);
		const auto written = ::memory::write_held(token, from, data.first(count));
		const auto now = uptime::utc_seconds();
		const qos::SpinLock::Hold hold{lock_};
		if (auto *file = with_token(token); file != nullptr) {	// maybe renamed meanwhile
			file->size = std::max(file->size, from + written);
			file->modified = now;
		}
		return written;
	}

	bool make_directory(const std::uint32_t program, const std::string_view path) override
	{
		return add(program, path, true);
	}

	bool create(const std::uint32_t program, const std::string_view path) override
	{
		return add(program, path, false);
	}

	bool truncate(const std::uint32_t program, const std::string_view path, const std::uint64_t size) override
	{
		const auto now = uptime::utc_seconds();
		std::uint32_t token;
		{
			const qos::SpinLock::Hold hold{lock_};
			auto *file = find(program, path);
			if (file == nullptr || file->is_directory || size > file->size) {
				return false;
			}
			file->size = static_cast<std::uint32_t>(size);
			file->modified = now;
			token = file->token;
		}
		return ::memory::shrink_held(token, static_cast<std::uint32_t>(size));
	}

	// a directory only when nothing is in it (rmdir)
	bool remove(const std::uint32_t program, const std::string_view path) override
	{
		std::uint32_t token;
		{
			const qos::SpinLock::Hold hold{lock_};
			auto *file = find(program, path);
			if (file == nullptr || (file->is_directory && has_inside(program, path))) {
				return false;
			}
			token = file->token;
			erase(*file);
		}
		free_block(token);
		return true;
	}

	// A file over a file, a directory (with what is in it) over an empty
	// one or none; never into itself
	bool rename(const std::uint32_t program, const std::string_view from, const std::string_view to) override
	{
		if (!is_path(to)) {
			return false;
		}
		std::uint32_t replaced_token = 0;
		{
			const qos::SpinLock::Hold hold{lock_};
			const auto *moved = find(program, from);
			if (moved == nullptr || !is_directory(program, parent_of(to)) || is_below(to, from)) {
				return false;
			}
			if (from == to) {
				return true;
			}
			const bool moves_directory = moved->is_directory;
			if (auto *replaced = find(program, to); replaced != nullptr) {
				if (replaced->is_directory != moves_directory || (moves_directory && has_inside(program, to))) {
					return false;
				}
				replaced_token = replaced->token;
				erase(*replaced);	// moves the entries after it in the list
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
		}
		free_block(replaced_token);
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
		return FAILED;	// no links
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

	// In pages: what the program holds and may still add (its DATA limit,
	// qos/modules/memory.h)
	bool space(const std::uint32_t program, Space &space) override
	{
		const std::uint64_t held = ::memory::held_pages(program);
		const std::uint64_t room = ::memory::held_room(program);
		space = Space{VolumeKind::MEMORY, ::memory::PAGE_SIZE, held + room, room};
		return true;
	}

	void forget(const std::uint32_t program) override
	{
		std::vector<std::uint32_t> tokens;
		{
			const qos::SpinLock::Hold hold{lock_};
			if (files_ == nullptr) {
				return;
			}
			for (const auto &file : *files_) {
				if (file.program == program && file.token != 0) {
					tokens.push_back(file.token);
				}
			}
			std::erase_if(*files_, [program](const File &file) { return file.program == program; });
		}
		for (const auto token : tokens) {
			free_block(token);
		}
	}

private:
	// A new file or directory at path, in a directory there is
	// (a file with its block, freed again if it can't be added)
	bool add(const std::uint32_t program, const std::string_view path, const bool is_directory_wanted)
	{
		if (!is_path(path)) {
			return false;
		}
		const auto now = uptime::utc_seconds();
		const auto token = is_directory_wanted ? 0 : ::memory::make_held(program);
		if (!is_directory_wanted && token == 0) {
			return false;
		}
		bool is_added = false;
		{
			const qos::SpinLock::Hold hold{lock_};
			if (files_ == nullptr) {
				files_ = new std::vector<File>;
			}
			if (find(program, path) == nullptr && is_directory(program, parent_of(path))) {
				files_->push_back(File{program, std::string{path}, token, 0, is_directory_wanted, now});
				is_added = true;
			}
		}
		if (!is_added) {
			free_block(token);
		}
		return is_added;
	}

	// The lock is not held: the block of token freed (0: none)
	static void free_block(const std::uint32_t token)
	{
		if (token != 0) {
			::memory::free_held(token);
		}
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

	// The lock is held: the file whose block token is
	File *with_token(const std::uint32_t token)
	{
		if (files_ == nullptr) {
			return nullptr;
		}
		const auto found = std::ranges::find_if(*files_, [token](const File &file) { return file.token == token; });
		return found == files_->end() ? nullptr : &*found;
	}

	// The lock is held; its block is the caller's to free
	void erase(File &file)
	{
		files_->erase(files_->begin() + (&file - files_->data()));
	}

	qos::SpinLock lock_;
	std::vector<File> *files_ = nullptr;	// made at the first create, never freed
};

constinit MemoryLayer layer;

} // namespace fs::layers::memory::detail

namespace fs::layers {

Layer &memory_layer()
{
	return memory::detail::layer;
}

} // namespace fs::layers
