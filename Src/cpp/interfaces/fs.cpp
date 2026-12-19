// The caller's side of the module fs's interface (qos/modules/fs.h): the
// overloads that give an entry's whole name, as long as it is. Built into
// libqosrt.a (programs).
#include "qos/modules/fs.h"

#include <span>
#include <string>
#include <string_view>

namespace fs::detail {

std::span<char> bytes_of(Entry &entry)
{
	return std::span<char>{reinterpret_cast<char *>(&entry), sizeof(entry)};
}

// call(entry, room) until the name had room: name as long as entry says
template <typename Call>
bool with_whole_name(Entry &entry, std::string &name, const Call call)
{
	name.resize(name.capacity());	// what it has room for already
	for (;;) {
		if (!call(bytes_of(entry), std::span<char>{name.data(), name.size()})) {
			return false;
		}
		const bool had_room = entry.name_length <= name.size();
		name.resize(entry.name_length);
		if (had_room) {
			return true;
		}	// longer than there was room for: again with room for it
	}
}

} // namespace fs::detail

bool fs::entry(const std::string_view directory, const std::uint32_t index, Entry &entry, std::string &name)
{
	return detail::with_whole_name(entry, name, [&](const std::span<char> out, const std::span<char> room) {
		return fs::entry(directory, index, out, room);
	});
}

bool fs::status(const std::string_view path, Entry &entry, std::string &name)
{
	return detail::with_whole_name(entry, name, [&](const std::span<char> out, const std::span<char> room) {
		return fs::status(path, out, room);
	});
}

bool fs::mount_point(const std::uint32_t index, Entry &entry, std::string &name)
{
	return detail::with_whole_name(entry, name, [&](const std::span<char> out, const std::span<char> room) {
		return fs::mount_point(index, out, room);
	});
}
