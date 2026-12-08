// The files the module channels' connections lead to (files.h)
#include "files.h"

#include "qos/memory.h"
#include "qos/spinlock.h"

#include <cstdint>
#include <optional>
#include <string_view>

namespace channels::files::detail {

constexpr std::uint32_t FILES = 32;	// as many as connections: each may have its own

struct OpenFile {
	char path[MAX_PATH];
	std::uint32_t path_length;
	std::uint32_t offset;
	std::uint32_t users;	// 0: a free entry
};

// No member initialisers: zero, in .bss
OpenFile files[FILES];
qos::SpinLock lock;

} // namespace channels::files::detail

namespace channels::files {

std::optional<std::uint32_t> open(const std::string_view path, const std::uint32_t offset)
{
	if (path.size() > MAX_PATH) {
		return std::nullopt;
	}
	const qos::SpinLock::Hold hold{detail::lock};
	for (std::uint32_t file = 0; file < detail::FILES; ++file) {
		auto &entry = detail::files[file];
		if (entry.users == 0) {
			memcpy(entry.path, path.data(), path.size());
			entry.path_length = path.size();
			entry.offset = offset;
			entry.users = 1;
			return file;
		}
	}
	return std::nullopt;
}

void hold(const std::uint32_t file)
{
	const qos::SpinLock::Hold hold{detail::lock};
	++detail::files[file].users;
}

void release(const std::uint32_t file)
{
	const qos::SpinLock::Hold hold{detail::lock};
	--detail::files[file].users;
}

std::string_view path(const std::uint32_t file)
{
	const auto &entry = detail::files[file];
	return {entry.path, entry.path_length};
}

std::uint32_t reserve(const std::uint32_t file, const std::uint32_t count)
{
	const qos::SpinLock::Hold hold{detail::lock};
	const auto start = detail::files[file].offset;
	detail::files[file].offset += count;
	return start;
}

std::uint32_t position(const std::uint32_t file)
{
	const qos::SpinLock::Hold hold{detail::lock};
	return detail::files[file].offset;
}

void advance(const std::uint32_t file, const std::uint32_t start, const std::uint32_t count)
{
	const qos::SpinLock::Hold hold{detail::lock};
	auto &offset = detail::files[file].offset;
	if (start + count > offset) {
		offset = start + count;
	}
}

} // namespace channels::files
