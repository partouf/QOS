#include "ext4/ext4_access.h"

#include <algorithm>
#include <cstdint>
#include <string_view>

namespace fs::ext4::access_detail {

constexpr std::uint32_t STICKY = 01000;

std::string_view directory_of(const std::string_view path)
{
	const auto slash = path.rfind('/');
	return slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
}

Result reach(Reader &reader, const std::string_view path, const Asker &asker, Node &node)
{
	switch (reader.reach(path, &asker, node)) {
	case Reached::FOUND: return Result::DONE;
	case Reached::ABSENT: return Result::NOT_FOUND;
	case Reached::REFUSED: break;
	}
	return Result::REFUSED;
}

// path's directory, if asker may add and take away names in it
Result reach_changeable(Reader &reader, const std::string_view path, const Asker &asker, Node &directory)
{
	if (const auto result = reach(reader, directory_of(path), asker, directory); result != Result::DONE) {
		return result;
	}
	return allows(directory.inode, asker, MAY_WRITE | MAY_EXECUTE) ? Result::DONE : Result::REFUSED;
}

Result reach_removable(Reader &reader, const std::string_view path, const Asker &asker, Node &directory, Node &node)
{
	if (const auto result = reach_changeable(reader, path, asker, directory); result != Result::DONE) {
		return result;
	}
	if (const auto result = reach(reader, path, asker, node); result != Result::DONE) {
		return result;
	}
	return allows_removal(directory.inode, node.inode, asker) ? Result::DONE : Result::REFUSED;
}

} // namespace fs::ext4::access_detail

namespace fs::ext4 {

bool Asker::is_in(const std::uint32_t wanted_group) const
{
	return wanted_group == group || std::ranges::contains(further_groups, wanted_group);
}

bool Asker::has_as_own(const Inode &inode) const
{
	return passes_all || inode.user() == user;
}

bool allows(const Inode &inode, const Asker &asker, const std::uint32_t wanted)
{
	const std::uint32_t mode = inode.mode;
	if (asker.passes_all) {
		return (wanted & MAY_EXECUTE) == 0 || inode.kind() == FileKind::DIRECTORY || (mode & EXECUTE_BITS) != 0;
	}
	// the first that fits counts, also if a later one would allow more
	const std::uint32_t shift = inode.user() == asker.user ? 6 : asker.is_in(inode.group()) ? 3 : 0;
	return (mode >> shift & wanted) == wanted;
}

bool allows_contents(const Inode &inode, const Asker &asker, const std::uint32_t wanted)
{
	return asker.has_as_own(inode) || allows(inode, asker, wanted);
}

bool allows_removal(const Inode &directory, const Inode &node, const Asker &asker)
{
	return (directory.mode & access_detail::STICKY) == 0 || asker.has_as_own(node) || asker.has_as_own(directory);
}

Result may_make(Reader &reader, const std::string_view path, const Asker &asker)
{
	Node directory;
	return access_detail::reach_changeable(reader, path, asker, directory);
}

Result may_remove(Reader &reader, const std::string_view path, const Asker &asker)
{
	Node directory;
	Node node;
	return access_detail::reach_removable(reader, path, asker, directory, node);
}

Result may_rename(Reader &reader, const std::string_view from, const std::string_view to, const Asker &asker)
{
	Node old_directory;
	Node new_directory;
	Node node;
	Node replaced;
	if (const auto result = access_detail::reach_removable(reader, from, asker, old_directory, node); result != Result::DONE) {
		return result;
	}
	if (const auto result = access_detail::reach_removable(reader, to, asker, new_directory, replaced);
		result != Result::DONE && result != Result::NOT_FOUND) {
		return result;
	}
	// a directory that moves gets another ".."
	const bool is_moved = old_directory.number != new_directory.number;
	return !is_moved || !node.is_directory() || allows(node.inode, asker, MAY_WRITE) ? Result::DONE : Result::REFUSED;
}

} // namespace fs::ext4
