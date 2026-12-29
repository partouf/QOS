// For a program that has to run on an fs of before its 64-bit sizes too
// (2026-12-29): sbin/pkg and sbin/update, which bring the new one. Every
// call of the functions below that the program links, the C library's
// included, comes here (the linker's --wrap: cmake/FsOldOrNew.cmake) and
// goes on to the 64-bit export, or to the 32-bit one where the running fs
// hasn't that: both are weak, so QKernel makes a missing one 0. On such an
// fs a file ends below 4GB.
// Compiled with -fPIC: only an address from the GOT can be 0.
#include "qos/modules/fs.h"

#include <cstring>
#include <limits>

#define QOS_VIEW "St17basic_string_viewIcSt11char_traitsIcEE"
#define QOS_BUFFER "St4spanIcLm18446744073709551615EE"
#define QOS_DATA "St4spanIKcLm18446744073709551615EE"

namespace fs::either {

[[gnu::weak, gnu::noplt]] std::uint32_t read_64(std::string_view, std::uint64_t, std::span<char>)
	asm("__real__ZN2fs4readE" QOS_VIEW "m" QOS_BUFFER);
[[gnu::weak, gnu::noplt]] std::uint32_t read_32(std::string_view, std::uint32_t, std::span<char>)
	asm("_ZN2fs4readE" QOS_VIEW "j" QOS_BUFFER);
[[gnu::weak, gnu::noplt]] std::uint32_t write_64(std::string_view, std::uint64_t, std::span<const char>)
	asm("__real__ZN2fs5writeE" QOS_VIEW "m" QOS_DATA);
[[gnu::weak, gnu::noplt]] std::uint32_t write_32(std::string_view, std::uint32_t, std::span<const char>)
	asm("_ZN2fs5writeE" QOS_VIEW "j" QOS_DATA);
[[gnu::weak, gnu::noplt]] bool truncate_64(std::string_view, std::uint64_t)
	asm("__real__ZN2fs8truncateE" QOS_VIEW "m");
[[gnu::weak, gnu::noplt]] bool truncate_32(std::string_view, std::uint32_t)
	asm("_ZN2fs8truncateE" QOS_VIEW "j");

// The same name in both, another size or Entry
std::uint64_t real_size(std::string_view) asm("__real__ZN2fs4sizeE" QOS_VIEW);
bool real_status(std::string_view, std::span<char>, std::span<char>) asm("__real__ZN2fs6statusE" QOS_VIEW QOS_BUFFER "S5_");
bool real_entry(std::string_view, std::uint32_t, std::span<char>, std::span<char>)
	asm("__real__ZN2fs5entryE" QOS_VIEW "j" QOS_BUFFER "S5_");
bool real_mount_point(std::uint32_t, std::span<char>, std::span<char>) asm("__real__ZN2fs11mount_pointEj" QOS_BUFFER "S1_");

std::uint32_t read(std::string_view, std::uint64_t, std::span<char>) asm("__wrap__ZN2fs4readE" QOS_VIEW "m" QOS_BUFFER);
std::uint32_t write(std::string_view, std::uint64_t, std::span<const char>) asm("__wrap__ZN2fs5writeE" QOS_VIEW "m" QOS_DATA);
bool truncate(std::string_view, std::uint64_t) asm("__wrap__ZN2fs8truncateE" QOS_VIEW "m");
std::uint64_t size(std::string_view) asm("__wrap__ZN2fs4sizeE" QOS_VIEW);
bool status(std::string_view, std::span<char>, std::span<char>) asm("__wrap__ZN2fs6statusE" QOS_VIEW QOS_BUFFER "S5_");
bool entry(std::string_view, std::uint32_t, std::span<char>, std::span<char>)
	asm("__wrap__ZN2fs5entryE" QOS_VIEW "j" QOS_BUFFER "S5_");
bool mount_point(std::uint32_t, std::span<char>, std::span<char>) asm("__wrap__ZN2fs11mount_pointEj" QOS_BUFFER "S1_");

constexpr std::uint32_t NO_SIZE_32 = std::numeric_limits<std::uint32_t>::max();

// fs::Entry of the old fs
struct Entry32 {
	Type type;
	std::uint32_t size;
	std::uint32_t flags;
	std::uint32_t name_length;
	std::uint32_t clearance;
};
static_assert(sizeof(Entry32) == 20);

bool is_old()
{
	return read_64 == nullptr;
}

std::uint64_t widened(const std::uint32_t size)
{
	return size == NO_SIZE_32 ? NO_SIZE : size;
}

// call(buffer) fills an Entry of the running fs; out gets one of now
template <typename Call>
bool fill(const std::span<char> out, const Call call)
{
	if (!is_old() || out.size() != sizeof(Entry)) {
		return call(out);
	}
	Entry32 old;
	if (!call(std::span<char>{reinterpret_cast<char *>(&old), sizeof(old)})) {
		return false;
	}
	Entry entry{};
	entry.type = old.type;
	entry.size = widened(old.size);
	entry.flags = old.flags;
	entry.name_length = old.name_length;
	entry.clearance = old.clearance;
	std::memcpy(out.data(), &entry, sizeof(entry));
	return true;
}

} // namespace fs::either

std::uint32_t fs::either::read(const std::string_view path, const std::uint64_t offset, const std::span<char> buffer)
{
	if (!is_old()) {
		return read_64(path, offset, buffer);
	}
	if (offset > NO_SIZE_32) {	// past any file's end
		return fs::exists(path) ? 0 : FAILED;
	}
	return read_32(path, static_cast<std::uint32_t>(offset), buffer);
}

std::uint32_t fs::either::write(const std::string_view path, const std::uint64_t offset, const std::span<const char> data)
{
	if (!is_old()) {
		return write_64(path, offset, data);
	}
	return offset > NO_SIZE_32 ? FAILED : write_32(path, static_cast<std::uint32_t>(offset), data);
}

bool fs::either::truncate(const std::string_view path, const std::uint64_t size)
{
	if (!is_old()) {
		return truncate_64(path, size);
	}
	return size < NO_SIZE_32 && truncate_32(path, static_cast<std::uint32_t>(size));
}

std::uint64_t fs::either::size(const std::string_view path)
{
	const auto size = real_size(path);
	return is_old() ? widened(static_cast<std::uint32_t>(size)) : size;
}

bool fs::either::status(const std::string_view path, const std::span<char> out, const std::span<char> name)
{
	return fill(out, [&](const std::span<char> buffer) { return real_status(path, buffer, name); });
}

bool fs::either::entry(const std::string_view directory, const std::uint32_t index, const std::span<char> out,
	const std::span<char> name)
{
	return fill(out, [&](const std::span<char> buffer) { return real_entry(directory, index, buffer, name); });
}

bool fs::either::mount_point(const std::uint32_t index, const std::span<char> out, const std::span<char> name)
{
	return fill(out, [&](const std::span<char> buffer) { return real_mount_point(index, buffer, name); });
}
