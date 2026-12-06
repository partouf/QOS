// Files on the disk for QKernel, through the module fs (see qos/kernel/files.h)
#include "qos/kernel/files.h"
#include "qos/kernel/symbols.h"

#include <cstdint>
#include <span>
#include <string_view>

using namespace std::literals;

// Internal to this file
namespace qos::files::detail {

// The exports of the module fs QKernel calls (the byte-span forms: the
// inline overloads in fs.h are for code linked against libfs.so)
using Read = std::uint32_t(std::string_view path, std::uint32_t offset, std::span<char> buffer);
using Entry = bool(std::string_view directory, std::uint32_t index, std::span<char> entry);
using Status = bool(std::string_view path, std::span<char> entry);

Read *read;
Entry *entry;
Status *status;

alignas(16) char buffer[WHOLE_MAX];	// ELF headers are read in place: aligned

bool find_exports()
{
	if (read == nullptr) {
		read = reinterpret_cast<Read *>(symbols::function(
			symbols::lookup("_ZN2fs4readESt17basic_string_viewIcSt11char_traitsIcEEjSt4spanIcLj4294967295EE"sv)));
		entry = reinterpret_cast<Entry *>(symbols::function(
			symbols::lookup("_ZN2fs5entryESt17basic_string_viewIcSt11char_traitsIcEEjSt4spanIcLj4294967295EE"sv)));
		status = reinterpret_cast<Status *>(symbols::function(
			symbols::lookup("_ZN2fs6statusESt17basic_string_viewIcSt11char_traitsIcEESt4spanIcLj4294967295EE"sv)));
	}
	return read != nullptr && entry != nullptr && status != nullptr;
}

std::span<char> bytes_of(::fs::Entry &entry)
{
	return std::span<char>{reinterpret_cast<char *>(&entry), sizeof(entry)};
}

} // namespace qos::files::detail

using namespace qos::files::detail;

namespace qos::files {

QOS_CALL bool available()
{
	return find_exports();
}

QOS_CALL bool status(const std::string_view path, ::fs::Entry &entry)
{
	return find_exports() && detail::status(path, bytes_of(entry));
}

QOS_CALL bool entry(const std::string_view directory, const std::uint32_t index, ::fs::Entry &entry)
{
	return find_exports() && detail::entry(directory, index, bytes_of(entry));
}

QOS_CALL std::uint32_t read(const std::string_view path, const std::uint32_t offset, const std::span<char> buffer)
{
	return find_exports() ? detail::read(path, offset, buffer) : ::fs::NO_SIZE;
}

QOS_CALL std::span<const char> read_whole(const std::string_view path)
{
	::fs::Entry entry;
	if (!find_exports() || !detail::status(path, bytes_of(entry)) || entry.size > WHOLE_MAX) {
		return {};	// not cut off at the buffer's end: refused
	}
	const auto size = detail::read(path, 0, std::span<char>{buffer, WHOLE_MAX});
	if (size == ::fs::NO_SIZE) {
		return {};
	}
	return std::span<const char>{buffer, size};
}

} // namespace qos::files
