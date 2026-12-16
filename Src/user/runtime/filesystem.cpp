// QOS's <filesystem> (Src/user/runtime/include/filesystem): what the header only
// declares, on top of the module fs (qos/modules/fs.h). Paths are taken from
// the working directory (qos/runtime/paths.h).
#include "qos/modules/fs.h"
#include "qos/runtime/paths.h"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string_view>

namespace std::filesystem::qos_detail {

// QOS's permissions: readable by everyone; directories and executable
// files also executable (searchable)
constexpr perms permissions_of(const ::fs::Entry &entry) noexcept
{
	constexpr perms READ = perms::owner_read | perms::group_read | perms::others_read;
	constexpr perms EXEC = perms::owner_exec | perms::group_exec | perms::others_exec;
	return entry.type == ::fs::Type::DIRECTORY || (entry.flags & ::fs::EXECUTABLE) != 0 ? READ | EXEC : READ;
}

} // namespace std::filesystem::qos_detail

namespace std::filesystem {

file_status status(const path &p)
{
	::fs::Entry entry;
	if (!::fs::status(::qos::runtime::paths::fs_path(p.native()), entry)) {
		return file_status{file_type::not_found};
	}
	switch (entry.type) {
	case ::fs::Type::REGULAR: return file_status{file_type::regular, qos_detail::permissions_of(entry)};
	case ::fs::Type::DIRECTORY: return file_status{file_type::directory, qos_detail::permissions_of(entry)};
	// fs's links (proc/self/exe, Docs/FsLayers.md) as what they are: not
	// followed here, as symlink_status would
	case ::fs::Type::LINK: return file_status{file_type::symlink, perms::all};
	case ::fs::Type::DEVICE: return file_status{file_type::character, perms::owner_read | perms::owner_write
		| perms::group_read | perms::group_write | perms::others_read | perms::others_write};
	case ::fs::Type::STREAM: return file_status{file_type::fifo, perms::owner_read | perms::owner_write};
	case ::fs::Type::NOT_FOUND: return file_status{file_type::not_found};
	}
	return file_status{file_type::unknown};
}

bool exists(const path &p)
{
	return ::fs::exists(::qos::runtime::paths::fs_path(p.native()));
}

bool is_regular_file(const path &p)
{
	return is_regular_file(status(p));
}

bool is_directory(const path &p)
{
	return is_directory(status(p));
}

std::uintmax_t file_size(const path &p)
{
	const auto size = ::fs::size(::qos::runtime::paths::fs_path(p.native()));
	return size == ::fs::NO_SIZE ? static_cast<std::uintmax_t>(-1) : size;
}

// directory_entry

directory_entry::directory_entry(const filesystem::path &p) : path_{p}
{
}

void directory_entry::assign(const filesystem::path &p)
{
	path_ = p;
	refresh();
}

void directory_entry::replace_filename(const filesystem::path &p)
{
	assign(p);
}

void directory_entry::refresh() noexcept
{
	cached_type_ = file_type::none;
}

const filesystem::path &directory_entry::path() const noexcept
{
	return path_;
}

directory_entry::operator const filesystem::path &() const noexcept
{
	return path_;
}

file_status directory_entry::status() const
{
	return cached_type_ != file_type::none ? file_status{cached_type_, cached_perms_} : filesystem::status(path_);
}

bool directory_entry::exists() const
{
	return filesystem::exists(status());
}

bool directory_entry::is_regular_file() const
{
	return filesystem::is_regular_file(status());
}

bool directory_entry::is_directory() const
{
	return filesystem::is_directory(status());
}

std::uintmax_t directory_entry::file_size() const
{
	return cached_type_ != file_type::none ? cached_size_ : filesystem::file_size(path_);
}

bool operator==(const directory_entry &a, const directory_entry &b) noexcept
{
	return a.path_ == b.path_;
}

std::strong_ordering operator<=>(const directory_entry &a, const directory_entry &b) noexcept
{
	return a.path_ <=> b.path_;
}

void directory_entry::cache(const ::fs::Entry &entry) noexcept
{
	cached_type_ = entry.type == ::fs::Type::DIRECTORY ? file_type::directory : file_type::regular;
	cached_size_ = entry.size == ::fs::NO_SIZE ? static_cast<std::uintmax_t>(-1) : entry.size;
	cached_perms_ = qos_detail::permissions_of(entry);
}

// directory_iterator

directory_iterator::directory_iterator(const path &directory) : directory_{directory.native()}, at_end_{false}
{
	fetch_entry();
}

directory_iterator::directory_iterator(const directory_iterator &other)
{
	*this = other;
}

directory_iterator &directory_iterator::operator=(const directory_iterator &other)
{
	directory_ = other.directory_;
	index_ = other.index_;
	at_end_ = other.at_end_;
	path_length_ = other.path_length_;
	for (std::size_t i = 0; i < path_length_; ++i) {
		path_text_[i] = other.path_text_[i];
	}
	entry_ = other.entry_;
	point_entry();
	return *this;
}

directory_iterator::reference directory_iterator::operator*() const noexcept
{
	return entry_;
}

directory_iterator::pointer directory_iterator::operator->() const noexcept
{
	return &entry_;
}

directory_iterator &directory_iterator::operator++()
{
	++index_;
	fetch_entry();
	return *this;
}

bool operator==(const directory_iterator &a, const directory_iterator &b) noexcept
{
	return a.at_end_ == b.at_end_ && (a.at_end_ || a.index_ == b.index_);
}

void directory_iterator::fetch_entry()
{
	if (at_end_) {
		return;
	}
	std::size_t prefix = 0;
	if (!directory_.empty()) {
		if (directory_.size() + 1 >= MAX_PATH) {
			become_end();
			return;
		}
		for (const char c : directory_) {
			path_text_[prefix++] = c;
		}
		path_text_[prefix++] = '/';
	}
	::fs::Entry entry;
	if (!::fs::entry(::qos::runtime::paths::fs_path(directory_), index_, entry) || entry.name_length > sizeof(entry.name)
		|| entry.name_length > MAX_PATH - prefix) {
		become_end();	// the end (or a name too long)
		return;
	}
	for (std::size_t i = 0; i < entry.name_length; ++i) {
		path_text_[prefix + i] = entry.name[i];
	}
	path_length_ = prefix + entry.name_length;
	point_entry();
	entry_.cache(entry);
}

void directory_iterator::become_end()
{
	at_end_ = true;
	path_length_ = 0;
	entry_ = directory_entry{};
	point_entry();
}

void directory_iterator::point_entry()
{
	entry_.path_ = path{std::string_view{path_text_, path_length_}};
}

directory_iterator begin(directory_iterator it) noexcept
{
	return it;
}

directory_iterator end(const directory_iterator &) noexcept
{
	return {};
}

} // namespace std::filesystem
