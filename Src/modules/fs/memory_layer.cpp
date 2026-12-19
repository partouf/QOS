// The memory layer (memory_layer.h): every program's files in one list,
// told apart by program, under one lock of the layer's own. The list is
// made at the first create (a module runs no global constructors, and a
// program that mounts nothing costs nothing). A write that would pass the
// program's or the total limit writes what fits, as a full disk does.
#include "memory_layer.h"

#include "qos/memory.h"
#include "qos/spinlock.h"

#include <algorithm>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fs::layers::memory::detail {

struct File {
	std::uint32_t program;
	std::string name;
	std::vector<char> data;
};

// A file's name: one part, 1 to MEMORY_NAME_LIMIT bytes
bool is_file_name(const std::string_view name)
{
	return !name.empty() && name.size() <= MEMORY_NAME_LIMIT && name.find('/') == std::string_view::npos;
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
		entry = entry_named(file->name, Type::REGULAR, static_cast<std::uint32_t>(file->data.size()));
		return true;
	}

	std::uint32_t read(const std::uint32_t program, const std::string_view path, const std::uint32_t offset,
		const std::span<char> buffer) override
	{
		const qos::SpinLock::Hold hold{lock_};
		const auto *file = find(program, path);
		if (file == nullptr) {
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
		const qos::SpinLock::Hold hold{lock_};
		auto *file = find(program, path);
		if (file == nullptr || offset > file->data.size()) {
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
		return static_cast<std::uint32_t>(count);
	}

	// files only, no directories inside (Docs/FsLayers.md)
	bool make_directory(std::uint32_t, std::string_view) override { return false; }

	bool create(const std::uint32_t program, const std::string_view path) override
	{
		if (!is_file_name(path)) {
			return false;
		}
		const qos::SpinLock::Hold hold{lock_};
		if (files_ == nullptr) {
			files_ = new std::vector<File>;
		}
		if (find(program, path) != nullptr) {
			return false;
		}
		files_->push_back(File{program, std::string{path}, {}});
		return true;
	}

	bool truncate(const std::uint32_t program, const std::string_view path, const std::uint32_t size) override
	{
		const qos::SpinLock::Hold hold{lock_};
		auto *file = find(program, path);
		if (file == nullptr || size > file->data.size()) {
			return false;
		}
		total_ -= static_cast<std::uint32_t>(file->data.size() - size);
		file->data.resize(size);
		return true;
	}

	bool remove(const std::uint32_t program, const std::string_view path) override
	{
		const qos::SpinLock::Hold hold{lock_};
		auto *file = find(program, path);
		if (file == nullptr) {
			return false;
		}
		erase(*file);
		return true;
	}

	bool rename(const std::uint32_t program, const std::string_view from, const std::string_view to) override
	{
		if (!is_file_name(to)) {
			return false;
		}
		const qos::SpinLock::Hold hold{lock_};
		if (find(program, from) == nullptr) {
			return false;
		}
		if (from == to) {
			return true;
		}
		if (auto *replaced = find(program, to); replaced != nullptr) {
			erase(*replaced);	// moves the files after it in the list
		}
		find(program, from)->name = to;
		return true;
	}

	bool entry(const std::uint32_t program, const std::string_view directory, const std::uint32_t index,
		Listed &entry) override
	{
		if (!directory.empty()) {
			return false;
		}
		const qos::SpinLock::Hold hold{lock_};
		if (files_ == nullptr) {
			return false;
		}
		std::uint32_t seen = 0;
		for (const auto &file : *files_) {
			if (file.program == program && seen++ == index) {
				entry = entry_named(file.name, Type::REGULAR, static_cast<std::uint32_t>(file.data.size()));
				return true;
			}
		}
		return false;
	}

	std::uint32_t target(std::uint32_t, std::string_view, std::span<char>) override
	{
		return NO_SIZE;	// files only
	}

	bool attach(std::uint32_t) override
	{
		return true;	// files are made as they are created
	}

	bool set_flags(const std::uint32_t program, const std::string_view path, const std::uint32_t flags) override
	{
		return same_flags(*this, program, path, flags);	// keeps none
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
