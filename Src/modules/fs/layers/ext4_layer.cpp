// An ext4 volume as a layer of the module fs (ext4_layer.h)
#include "layers/ext4_layer.h"

#include "ext4/ext4_volume.h"
#include "layers/layer.h"

#include "qos/modules/fs.h"

#include <algorithm>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace fs::layers::ext4_detail {

Type type_of(const ext4::FileKind kind)
{
	switch (kind) {
	case ext4::FileKind::DIRECTORY: return Type::DIRECTORY;
	case ext4::FileKind::LINK: return Type::LINK;
	case ext4::FileKind::FIFO: return Type::STREAM;
	case ext4::FileKind::CHARACTER_DEVICE:
	case ext4::FileKind::BLOCK_DEVICE:
	case ext4::FileKind::SOCKET: return Type::DEVICE;	// shown, but not to be read
	case ext4::FileKind::REGULAR: break;
	}
	return Type::REGULAR;
}

// NO_SIZE for what fs's 32 bits can't say: such a file isn't read either
std::uint32_t size_of(const ext4::Node &node)
{
	switch (node.inode.kind()) {
	case ext4::FileKind::REGULAR:
	case ext4::FileKind::LINK: return static_cast<std::uint32_t>(std::min<std::uint64_t>(node.inode.size(), NO_SIZE));
	case ext4::FileKind::DIRECTORY: return NO_SIZE;
	case ext4::FileKind::FIFO:
	case ext4::FileKind::CHARACTER_DEVICE:
	case ext4::FileKind::BLOCK_DEVICE:
	case ext4::FileKind::SOCKET: return 0;
	}
	return NO_SIZE;	// its inode can't be read
}

Listed entry_of(const ext4::Node &node, const std::string_view name)
{
	auto entry = entry_named(name, type_of(node.inode.kind()), size_of(node));
	entry.modified = node.modified();
	if (entry.type == Type::REGULAR && (node.inode.mode & ext4::EXECUTE_BITS) != 0) {
		entry.flags = EXECUTABLE;
	}
	return entry;
}

} // namespace fs::layers::ext4_detail

namespace fs::layers {

Ext4Layer::Ext4Layer(ext4::Volume &volume)
	: volume_{&volume}
{
}

bool Ext4Layer::status(std::uint32_t, const std::string_view path, Listed &entry)
{
	ext4::Node node;
	if (!volume_->lookup(path, node)) {
		return false;
	}
	entry = ext4_detail::entry_of(node, path.substr(path.rfind('/') + 1));
	return true;
}

std::uint32_t Ext4Layer::read(std::uint32_t, const std::string_view path, const std::uint32_t offset, const std::span<char> buffer)
{
	ext4::Node node;
	std::uint32_t done = 0;
	return volume_->lookup(path, node) && ext4_detail::size_of(node) != NO_SIZE && volume_->read(node, offset, buffer, done)
		? done : NO_SIZE;
}

bool Ext4Layer::entry(std::uint32_t, const std::string_view directory, const std::uint32_t index, Listed &entry)
{
	ext4::Node node;
	if (!volume_->lookup(directory, node)) {
		return false;
	}
	ext4::Position position;
	{
		const qos::SpinLock::Hold hold{position_lock_};
		position = position_;
	}
	ext4::Node found;
	std::string name;
	if (!volume_->entry(node, index, position, found, name)) {
		return false;
	}
	{
		const qos::SpinLock::Hold hold{position_lock_};
		position_ = position;
	}
	entry = ext4_detail::entry_of(found, name);
	return true;
}

std::uint32_t Ext4Layer::target(std::uint32_t, const std::string_view path, const std::span<char> out)
{
	ext4::Node node;
	std::string target;
	if (!volume_->lookup(path, node) || !volume_->target(node, target)) {
		return NO_SIZE;
	}
	std::copy_n(target.begin(), std::min(out.size(), target.size()), out.begin());
	return static_cast<std::uint32_t>(target.size());
}

bool Ext4Layer::space(std::uint32_t, Space &space)
{
	space = Space{VolumeKind::EXT4, volume_->block_size(), volume_->block_count(), volume_->free_blocks()};
	return true;
}

bool Ext4Layer::set_flags(const std::uint32_t program, const std::string_view path, const std::uint32_t flags)
{
	return same_flags(*this, program, path, flags);
}

std::uint32_t Ext4Layer::write(std::uint32_t, std::string_view, std::uint32_t, std::span<const char>)
{
	return NO_SIZE;
}

bool Ext4Layer::create(std::uint32_t, std::string_view)
{
	return false;
}

bool Ext4Layer::make_directory(std::uint32_t, std::string_view)
{
	return false;
}

bool Ext4Layer::truncate(std::uint32_t, std::string_view, std::uint32_t)
{
	return false;
}

bool Ext4Layer::remove(std::uint32_t, std::string_view)
{
	return false;
}

bool Ext4Layer::rename(std::uint32_t, std::string_view, std::string_view)
{
	return false;
}

bool Ext4Layer::attach(std::uint32_t)
{
	return true;
}

void Ext4Layer::forget(std::uint32_t)
{
}

} // namespace fs::layers
