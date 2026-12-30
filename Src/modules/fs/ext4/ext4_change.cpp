// The changes an ext4 volume can have (ext4_change.h)
#include "ext4/ext4_change.h"

#include "ext4/ext4_checksums.h"
#include "ext4/ext4_reader.h"
#include "ext4/ext4_structures.h"
#include "ext4/ext4_volume.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <string_view>
#include <utility>

namespace fs::ext4::detail {

constexpr std::uint32_t MOST_LINKS = 65000;
constexpr std::size_t MOST_NAME = 255;
constexpr std::uint16_t FILE_MODE = 0644;
constexpr std::uint16_t DIRECTORY_MODE = 0755;
constexpr std::uint16_t LINK_MODE = 0777;	// as Linux has them: the target's mode counts
constexpr std::uint16_t SET_USER = 04000;	// Inode::mode
constexpr std::uint16_t SET_GROUP = 02000;
constexpr std::uint16_t GROUP_EXECUTE = 0010;
constexpr std::uint64_t MOST_FILE_BLOCKS = 0xFFFFFFFF;
constexpr std::uint32_t ROOT_ENTRIES = 4;	// of an extent tree

std::uint64_t attributes_of(const Inode &inode)
{
	return wide(inode.attributes_high, inode.attributes_low);
}

} // namespace fs::ext4::detail

namespace fs::ext4 {

Change::Change(Volume &volume, const std::uint32_t now)
	: Reader{volume.layout()}, volume_{volume}, now_{now}
{
}

bool Change::read_metadata(const std::uint64_t block, const std::uint32_t offset, const std::span<std::byte> out)
{
	if (const auto changed = changed_.find(block); changed != changed_.end()) {
		std::memcpy(out.data(), changed->second.get() + offset, out.size());
		return true;
	}
	return volume_.read_metadata(block, offset, out);
}

bool Change::read_blocks(const std::uint64_t first, const std::uint32_t count, const std::span<std::byte> out)
{
	return volume_.read_blocks(first, count, out);
}

bool Change::read_part(const std::uint64_t block, const std::uint32_t offset, const std::span<std::byte> out)
{
	return volume_.read_part(block, offset, out);
}

std::span<std::byte> Change::edit(const std::uint64_t block)
{
	if (const auto changed = changed_.find(block); changed != changed_.end()) {
		return bytes_of(changed->second);
	}
	auto copy = make_block();
	if (copy == nullptr || !volume_.read_metadata(block, 0, bytes_of(copy))) {
		return {};
	}
	return bytes_of(changed_[block] = std::move(copy));
}

std::span<std::byte> Change::edit(const std::uint64_t block, Block &&as_it_is)
{
	return bytes_of(changed_.try_emplace(block, std::move(as_it_is)).first->second);
}

std::span<std::byte> Change::fresh(const std::uint64_t block)
{
	auto &changed = changed_[block];
	if (changed == nullptr && (changed = make_block()) == nullptr) {
		changed_.erase(block);
		return {};
	}
	std::memset(changed.get(), 0, layout_.block_size);
	return bytes_of(changed);
}

bool Change::store(const Node &node)
{
	std::uint64_t block = 0;
	std::uint32_t offset = 0;
	if (!place_of(node.number, block, offset)) {
		return false;
	}
	const auto bytes = edit(block);
	if (bytes.empty()) {
		return false;
	}
	const auto record = bytes.subspan(offset, layout_.inode_size);
	put_record(record, node.inode);
	if (layout_.has_checksums) {
		checksums::seal_inode(layout_.seed, node.number, record);
	}
	has_large_file_ = has_large_file_ || (node.inode.kind() == FileKind::REGULAR && node.inode.size() > 0x7FFFFFFF);
	return true;
}

// Seconds past 2038: seconds is negative then, and extra's low 2 bits say
// how many times 2^32 to add
void Change::stamp(std::uint32_t &seconds, std::uint32_t &extra) const
{
	seconds = now_;
	extra = now_ > 0x7FFFFFFF ? 1 : 0;
}

void Change::stamp_changed(Node &node) const
{
	auto &inode = node.inode;
	std::uint32_t none = 0;
	stamp(inode.changed, inode.has_up_to(offsetof(Inode, changed_extra) + 4) ? inode.changed_extra : none);
}

void Change::touch(Node &node) const
{
	stamp_changed(node);
	auto &inode = node.inode;
	std::uint32_t none = 0;
	stamp(inode.modified, inode.has_up_to(offsetof(Inode, modified_extra) + 4) ? inode.modified_extra : none);
}

void Change::add_blocks(Node &node, const std::int64_t count) const
{
	auto &inode = node.inode;
	auto units = wide(inode.blocks_high, inode.blocks_low);
	units += static_cast<std::uint64_t>(count * (layout_.block_size / 512));
	inode.blocks_low = static_cast<std::uint32_t>(units);
	inode.blocks_high = static_cast<std::uint16_t>(units >> 32);
}

bool Change::may_change(const Node &node)
{
	return (node.inode.flags & (UNCHANGEABLE | ONLY_APPENDED_TO | COUNTS_WHOLE_BLOCKS)) == 0;
}

bool Change::add_directory_link(Node &directory, const int count) const
{
	auto &links = directory.inode.links;
	if (links == 1) {
		return true;	// too many to count
	}
	if (count > 0 && links >= detail::MOST_LINKS) {
		if (!layout_.has_many_subdirectories) {
			return false;
		}
		links = 1;
		return true;
	}
	links = static_cast<std::uint16_t>(links + count);
	return true;
}

Result Change::parent_of(const std::string_view path, Node &directory, std::string_view &name)
{
	const auto slash = path.rfind('/');
	name = slash == std::string_view::npos ? path : path.substr(slash + 1);
	const auto above = slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
	if (name.empty() || name == "." || name == ".." || name.size() > detail::MOST_NAME
		|| name.find('\0') != std::string_view::npos) {
		return Result::REFUSED;
	}
	if (!lookup(above, directory) || !directory.is_directory()) {
		return Result::NOT_FOUND;
	}
	return may_change(directory) ? Result::DONE : Result::REFUSED;
}

Result Change::find_file(const std::string_view path, Node &file)
{
	if (!lookup(path, file)) {
		return Result::NOT_FOUND;
	}
	return file.inode.kind() == FileKind::REGULAR && may_change(file) ? Result::DONE : Result::REFUSED;
}

Result Change::new_node(const FileKind kind, const Node &directory, const Owner owner, Node &node)
{
	const bool is_directory = kind == FileKind::DIRECTORY;
	if (const auto result = allocate_inode(directory.number, is_directory, node.number); result != Result::DONE) {
		return result;
	}
	std::uint64_t block = 0;
	std::uint32_t offset = 0;
	if (!place_of(node.number, block, offset)) {
		return Result::FAILED;
	}
	const auto bytes = edit(block);
	if (bytes.empty()) {
		return Result::FAILED;
	}
	const auto record = bytes.subspan(offset, layout_.inode_size);
	const auto generation = *view_of<std::uint32_t>(record.subspan(offsetof(Inode, generation))) + 1;
	std::memset(record.data(), 0, record.size());

	const auto &from = directory.inode;
	node.inode = Inode{};
	auto &inode = node.inode;
	inode.mode = static_cast<std::uint16_t>(static_cast<std::uint32_t>(kind) << 12
		| (is_directory ? detail::DIRECTORY_MODE | (from.mode & detail::SET_GROUP)
			: kind == FileKind::LINK ? detail::LINK_MODE : detail::FILE_MODE));
	inode.set_user(owner.user);
	inode.set_group((from.mode & detail::SET_GROUP) != 0 ? from.group() : owner.group);
	inode.links = is_directory ? 2 : 1;
	inode.flags = HAS_EXTENTS;
	inode.generation = generation;
	inode.extra_size = layout_.extra_size;
	put_record(std::as_writable_bytes(std::span{inode.content}), ExtentHeader{EXTENT_MAGIC, 0, detail::ROOT_ENTRIES, 0, 0});
	touch(node);
	stamp(inode.accessed, inode.accessed_extra);
	stamp(inode.created, inode.created_extra);
	if (layout_.inode_size == INODE_BASE) {	// (nothing after it to put them in)
		inode.accessed_extra = inode.created = inode.created_extra = 0;
	}
	return Result::DONE;
}

Result Change::make(const std::string_view path, const FileKind kind, const Owner owner)
{
	Node directory;
	std::string_view name;
	EntryPlace place;
	if (kind != FileKind::REGULAR && kind != FileKind::DIRECTORY) {
		return Result::REFUSED;
	}
	if (const auto result = parent_of(path, directory, name); result != Result::DONE) {
		return result;
	}
	if (const auto there = find(directory, name, place); there != Search::ABSENT) {
		return there == Search::FOUND ? Result::EXISTS : Result::FAILED;
	}
	Node node;
	if (const auto result = new_node(kind, directory, owner, node); result != Result::DONE) {
		return result;
	}
	if (kind == FileKind::DIRECTORY) {
		std::uint32_t file_block = 0;
		std::uint64_t block = 0;
		if (const auto result = append_block(node, file_block, block); result != Result::DONE) {
			return result;
		}
		const auto bytes = fresh(block);
		if (bytes.empty() || !make_first_block(node, directory.number, bytes)) {
			return Result::FAILED;
		}
		if (!add_directory_link(directory, 1)) {
			return Result::REFUSED;
		}
	}
	return store(node) ? insert(directory, name, node.number, kind) : Result::FAILED;
}

Result Change::put_target(Node &link, const std::string_view target)
{
	auto &inode = link.inode;
	if (target.size() < CONTENT_SIZE) {
		std::memset(inode.content, 0, CONTENT_SIZE);
		std::memcpy(inode.content, target.data(), target.size());
		inode.flags &= ~HAS_EXTENTS;
	} else {
		std::uint32_t file_block = 0;
		std::uint64_t block = 0;
		if (const auto result = append_block(link, file_block, block); result != Result::DONE) {
			return result;
		}
		const auto bytes = fresh(block);
		if (bytes.empty()) {
			return Result::FAILED;
		}
		std::memcpy(bytes.data(), target.data(), target.size());
	}
	inode.set_size(target.size());
	return Result::DONE;
}

Result Change::make_link(const std::string_view path, const std::string_view target, const Owner owner)
{
	Node directory;
	std::string_view name;
	EntryPlace place;
	if (target.empty() || target.size() >= layout_.block_size) {
		return Result::REFUSED;
	}
	if (const auto result = parent_of(path, directory, name); result != Result::DONE) {
		return result;
	}
	if (const auto there = find(directory, name, place); there != Search::ABSENT) {
		return there == Search::FOUND ? Result::EXISTS : Result::FAILED;
	}
	Node link;
	if (const auto result = new_node(FileKind::LINK, directory, owner, link); result != Result::DONE) {
		return result;
	}
	if (const auto result = put_target(link, target); result != Result::DONE) {
		return result;
	}
	return store(link) ? insert(directory, name, link.number, FileKind::LINK) : Result::FAILED;
}

Result Change::write(const std::string_view path, const std::uint64_t offset, const std::span<const std::byte> data,
	std::uint32_t &done)
{
	done = 0;
	Node file;
	if (const auto result = find_file(path, file); result != Result::DONE) {
		return result;
	}
	if (offset > file.inode.size()) {
		return Result::REFUSED;
	}
	Tree tree;
	if (!load_tree(file, tree)) {
		return Result::FAILED;
	}
	const std::uint64_t size = layout_.block_size;
	const auto most = detail::MOST_FILE_BLOCKS * size;
	auto end = std::min(offset + std::min<std::uint64_t>(data.size(), std::numeric_limits<std::uint32_t>::max()), most);
	if (end <= offset) {
		return Result::DONE;
	}
	const auto last = (end - 1) / size;
	bool is_tree_changed = false;
	for (auto block = offset / size; block <= last;) {
		Piece piece{};
		const auto wanted = static_cast<std::uint32_t>(last - block + 1);
		const auto result = take_piece(file, tree, static_cast<std::uint32_t>(block), wanted, piece);
		if (result == Result::NO_SPACE && !volume_.has_freed_blocks() && block * size > offset) {
			end = block * size;	// what there is room for
			break;
		}
		if (result != Result::DONE) {
			return result;
		}
		if (!write_piece(piece, offset, data)) {
			return Result::FAILED;
		}
		is_tree_changed = is_tree_changed || piece.is_new;
		block += piece.count;
	}
	if (is_tree_changed) {
		if (const auto result = store_tree(file, tree); result != Result::DONE) {
			return result;
		}
	}
	if (end > file.inode.size()) {
		file.inode.set_size(end);
	}
	auto &mode = file.inode.mode;
	mode = static_cast<std::uint16_t>(mode & ~(detail::SET_USER | ((mode & detail::GROUP_EXECUTE) != 0 ? detail::SET_GROUP : 0)));
	touch(file);
	if (!store(file)) {
		return Result::FAILED;
	}
	done = static_cast<std::uint32_t>(end - offset);
	return Result::DONE;
}

Result Change::truncate(const std::string_view path, const std::uint64_t size)
{
	Node file;
	if (const auto result = find_file(path, file); result != Result::DONE) {
		return result;
	}
	if (size >= file.inode.size()) {
		return size == file.inode.size() ? Result::DONE : Result::REFUSED;
	}
	Tree tree;
	const auto kept = (size + layout_.block_size - 1) / layout_.block_size;
	if (!load_tree(file, tree) || !cut_tree(file, tree, kept)) {
		return Result::FAILED;
	}
	if (const auto result = store_tree(file, tree); result != Result::DONE) {
		return result;
	}
	// zeros after the new end, as every file has them there
	if (const auto in_block = static_cast<std::uint32_t>(size % layout_.block_size);
		in_block != 0 && !tree.extents.empty() && tree.extents.back().end() == kept && !tree.extents.back().is_reserved()) {
		const auto &last = tree.extents.back();
		const auto zeros = make_block();
		if (zeros == nullptr) {
			return Result::FAILED;
		}
		std::memset(zeros.get(), 0, layout_.block_size);
		if (!volume_.blocks_.write_part(last.start() + last.block_count() - 1, in_block, bytes_of(zeros).subspan(in_block))) {
			return Result::FAILED;
		}
	}
	file.inode.set_size(size);
	touch(file);
	return store(file) ? Result::DONE : Result::FAILED;
}

Result Change::set_executable(const std::string_view path, const bool is_executable)
{
	Node file;
	if (const auto result = find_file(path, file); result != Result::DONE) {
		return result;
	}
	auto &mode = file.inode.mode;
	const bool is_now = (mode & EXECUTE_BITS) != 0;
	if (is_now == is_executable) {
		return Result::DONE;
	}
	// for whoever may read it, as chmod +x does
	mode = static_cast<std::uint16_t>(is_executable ? mode | ((mode & 0444) >> 2) | 0100 : mode & ~EXECUTE_BITS);
	stamp_changed(file);
	return store(file) ? Result::DONE : Result::FAILED;
}

Result Change::set_ownership(const std::string_view path, const std::uint32_t permissions, const Owner owner)
{
	Node node;
	if (!lookup(path, node)) {
		return Result::NOT_FOUND;
	}
	if (!may_change(node)) {
		return Result::REFUSED;
	}
	auto &inode = node.inode;
	inode.mode = static_cast<std::uint16_t>((inode.mode & ~PERMISSION_BITS) | (permissions & PERMISSION_BITS));
	inode.set_user(owner.user);
	inode.set_group(owner.group);
	stamp_changed(node);
	return store(node) ? Result::DONE : Result::FAILED;
}

Result Change::drop_attributes(Node &node)
{
	const auto number = detail::attributes_of(node.inode);
	if (number == 0) {
		return Result::DONE;
	}
	const auto bytes = are_in_volume(number, 1) ? edit(number) : std::span<std::byte>{};
	if (bytes.empty()) {
		return Result::FAILED;
	}
	auto &header = *view_of<AttributesHeader>(bytes);
	if (header.magic != ATTRIBUTES_MAGIC || header.users == 0) {
		return Result::FAILED;
	}
	add_blocks(node, -1);
	node.inode.attributes_low = 0;
	node.inode.attributes_high = 0;
	if (header.users == 1) {
		return free(number, 1) ? Result::DONE : Result::FAILED;
	}
	--header.users;
	if (layout_.has_checksums) {
		header.checksum = checksums::of_attributes(layout_.seed, number, bytes);
	}
	return Result::DONE;
}

Result Change::erase(Node &node)
{
	const bool is_directory = node.is_directory();
	if (const auto result = drop_attributes(node); result != Result::DONE) {
		return result;
	}
	auto &inode = node.inode;
	if ((inode.flags & HAS_EXTENTS) != 0) {
		Tree tree;
		if (!load_tree(node, tree) || !cut_tree(node, tree, 0) || store_tree(node, tree) != Result::DONE) {
			return Result::FAILED;
		}
	} else if (inode.blocks_low != 0 || inode.blocks_high != 0) {
		return Result::REFUSED;	// a block map, ext3's
	}
	inode.links = 0;
	inode.set_size(0);
	inode.deleted = now_;
	touch(node);
	return store(node) && free_inode(node.number, is_directory) ? Result::DONE : Result::FAILED;
}

Result Change::drop_link(Node &node)
{
	if (node.is_directory() || node.inode.links <= 1) {
		return erase(node);
	}
	--node.inode.links;
	std::uint32_t none = 0;
	stamp(node.inode.changed, node.inode.has_up_to(offsetof(Inode, changed_extra) + 4) ? node.inode.changed_extra : none);
	return store(node) ? Result::DONE : Result::FAILED;
}

Result Change::remove(const std::string_view path)
{
	Node directory;
	std::string_view name;
	EntryPlace place;
	Node node;
	if (const auto result = parent_of(path, directory, name); result != Result::DONE) {
		return result;
	}
	if (const auto there = find(directory, name, place); there != Search::FOUND) {
		return there == Search::ABSENT ? Result::NOT_FOUND : Result::FAILED;
	}
	if (!this->node(place.inode, node)) {
		return Result::FAILED;
	}
	if (!may_change(node)) {
		return Result::REFUSED;
	}
	if (node.is_directory()) {
		if (const auto inside = is_empty(node); inside != Search::ABSENT) {
			return inside == Search::FOUND ? Result::REFUSED : Result::FAILED;
		}
		static_cast<void>(add_directory_link(directory, -1));
	}
	return remove_entry(directory, place) ? drop_link(node) : Result::FAILED;
}

Result Change::rename(const std::string_view from, const std::string_view to)
{
	Node old_directory;
	Node new_directory;
	std::string_view old_name;
	std::string_view new_name;
	EntryPlace old_place;
	EntryPlace new_place;
	Node node;
	if (const auto result = parent_of(from, old_directory, old_name); result != Result::DONE) {
		return result;
	}
	if (const auto result = parent_of(to, new_directory, new_name); result != Result::DONE) {
		return result;
	}
	if (const auto there = find(old_directory, old_name, old_place); there != Search::FOUND) {
		return there == Search::ABSENT ? Result::NOT_FOUND : Result::FAILED;
	}
	if (!this->node(old_place.inode, node)) {
		return Result::FAILED;
	}
	if (!may_change(node)) {
		return Result::REFUSED;
	}
	const bool is_directory = node.is_directory();
	const bool is_moved = old_directory.number != new_directory.number;
	if (is_directory) {
		if (const auto inside = is_inside(new_directory.number, node.number); inside != Search::ABSENT) {
			return inside == Search::FOUND ? Result::REFUSED : Result::FAILED;
		}
	}
	const auto there = find(new_directory, new_name, new_place);
	if (there == Search::DAMAGED) {
		return Result::FAILED;
	}
	if (there == Search::FOUND) {
		if (new_place.inode == node.number) {
			return Result::DONE;	// two names of the same file, as POSIX has it
		}
		Node replaced;
		if (!this->node(new_place.inode, replaced)) {
			return Result::FAILED;
		}
		if (!may_change(replaced) || replaced.is_directory() != is_directory) {
			return Result::REFUSED;
		}
		if (is_directory) {
			if (const auto inside = is_empty(replaced); inside != Search::ABSENT) {
				return inside == Search::FOUND ? Result::REFUSED : Result::FAILED;
			}
			static_cast<void>(add_directory_link(new_directory, -1));
		}
		if (!replace_entry(new_directory, new_place, node.number, node.inode.kind())) {
			return Result::FAILED;
		}
		if (const auto result = drop_link(replaced); result != Result::DONE) {
			return result;
		}
	} else if (const auto result = insert(new_directory, new_name, node.number, node.inode.kind()); result != Result::DONE) {
		return result;
	}
	if (is_directory && is_moved) {
		if (!add_directory_link(new_directory, 1)) {
			return Result::REFUSED;
		}
		if (!store(new_directory) || !set_parent(node, new_directory.number)) {
			return Result::FAILED;
		}
		static_cast<void>(add_directory_link(old_directory, -1));
	}
	// The old name last, looked for again: the new one may have moved it
	// (a block split). In the same directory, that is what new_directory is now.
	auto &left = is_moved ? old_directory : new_directory;
	if (find(left, old_name, old_place) != Search::FOUND || !remove_entry(left, old_place)) {
		return Result::FAILED;
	}
	std::uint32_t none = 0;
	stamp(node.inode.changed, node.inode.has_up_to(offsetof(Inode, changed_extra) + 4) ? node.inode.changed_extra : none);
	return store(node) ? Result::DONE : Result::FAILED;
}

Result Change::finish()
{
	if (changed_.empty() && free_blocks_ == 0 && free_inodes_ == 0) {
		return Result::DONE;
	}
	if (!volume_.read_only_reason().empty() || !store_groups()) {
		return Result::FAILED;
	}
	const auto block = edit(layout_.superblock_block());
	if (block.empty()) {
		return Result::FAILED;
	}
	const auto record = block.subspan(layout_.superblock_offset(), sizeof(Superblock));
	auto &superblock = *view_of<Superblock>(record);
	const auto free_blocks = volume_.free_blocks() + static_cast<std::uint64_t>(free_blocks_);
	superblock.free_blocks_low = static_cast<std::uint32_t>(free_blocks);
	if ((superblock.incompatible & incompatible::WIDE) != 0) {
		superblock.free_blocks_high = static_cast<std::uint32_t>(free_blocks >> 32);
	}
	superblock.free_inodes += static_cast<std::uint32_t>(free_inodes_);
	superblock.written = now_;
	if (has_large_file_) {
		superblock.read_only_compatible |= read_only_compatible::LARGE_FILES;
	}
	if (volume_.has_journal_) {
		superblock.incompatible |= incompatible::RECOVER;
	} else {
		superblock.state = static_cast<std::uint16_t>(superblock.state & ~STATE_CLEAN);
	}
	if (layout_.has_checksums) {
		checksums::seal_superblock(record);
	}
	return volume_.merge(std::move(changed_), std::move(freed_), free_blocks_, now_) ? Result::DONE : Result::FAILED;
}

} // namespace fs::ext4
