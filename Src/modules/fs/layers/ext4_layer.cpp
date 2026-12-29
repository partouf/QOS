// An ext4 volume as a layer of the module fs (ext4_layer.h)
#include "layers/ext4_layer.h"

#include "call_log.h"
#include "ext4/ext4_change.h"
#include "ext4/ext4_reader.h"
#include "ext4/ext4_volume.h"
#include "layers/layer.h"
#include "shared_lock.h"

#include "qos/spinlock.h"
#include "qos/text_line.h"
#include "qos/modules/debug.h"
#include "qos/modules/fs.h"
#include "qos/modules/uptime.h"

#include <algorithm>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace fs::layers::ext4_detail {

constexpr std::uint32_t COMMIT_DELAY_MS = 1000;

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

Ext4Layer::Ext4Layer(ext4::Volume &volume, const std::string_view point, const bool is_read_only)
	: volume_{&volume}, point_{point}, is_read_only_{is_read_only}
{
}

bool Ext4Layer::status(std::uint32_t, const std::string_view path, Listed &entry)
{
	const SharedLock::Reading reading{volume_->lock()};
	ext4::Node node;
	if (!volume_->lookup(path, node)) {
		return false;
	}
	entry = ext4_detail::entry_of(node, path.substr(path.rfind('/') + 1));
	return true;
}

std::uint32_t Ext4Layer::read(std::uint32_t, const std::string_view path, const std::uint32_t offset, const std::span<char> buffer)
{
	const SharedLock::Reading reading{volume_->lock()};
	ext4::Node node;
	std::uint32_t done = 0;
	return volume_->lookup(path, node) && ext4_detail::size_of(node) != NO_SIZE && volume_->read(node, offset, buffer, done)
		? done : NO_SIZE;
}

bool Ext4Layer::entry(std::uint32_t, const std::string_view directory, const std::uint32_t index, Listed &entry)
{
	const SharedLock::Reading reading{volume_->lock()};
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
	const SharedLock::Reading reading{volume_->lock()};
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
	const SharedLock::Reading reading{volume_->lock()};
	space = Space{VolumeKind::EXT4, volume_->layout().block_size, volume_->layout().blocks, volume_->free_blocks()};
	return true;
}

template <typename Operation>
ext4::Result Ext4Layer::change(Operation operation)
{
	if (is_read_only_) {
		return ext4::Result::REFUSED;
	}
	const qos::SpinLock::HoldKeepingInterrupts hold{change_lock_};
	if (volume_->has_failed()) {
		return ext4::Result::FAILED;
	}
	if (!volume_->has_changes()) {
		changed_at_ = uptime::milliseconds();
	}
	const auto result = ext4::apply(*volume_, uptime::utc_seconds(), operation);
	{
		const qos::SpinLock::Hold position{position_lock_};
		position_ = {};		// entries may be elsewhere now
	}
	// commit_late only tries the lock: a program that keeps writing can
	// keep it from ever getting it
	const bool is_overdue = volume_->has_changes()
		&& uptime::milliseconds() - changed_at_ >= 2 * ext4_detail::COMMIT_DELAY_MS;
	if (is_overdue || volume_->has_failed()) {
		static_cast<void>(commit_held());	// (says so if it failed)
	}
	return result;
}

bool Ext4Layer::commit_held()
{
	if (volume_->commit(uptime::utc_seconds())) {
		return true;
	}
	qos::TextLine line;
	debug::print(line.add("fs: ").add(point_).add(": the disk failed: no more changes to it\n").view());
	return false;
}

bool Ext4Layer::commit()
{
	const qos::SpinLock::HoldKeepingInterrupts hold{change_lock_};
	return !volume_->has_failed() && commit_held();
}

void Ext4Layer::commit_late()
{
	if (is_read_only_ || !change_lock_.try_lock()) {
		return;
	}
	if (volume_->has_changes() && !volume_->has_failed()
		&& uptime::milliseconds() - changed_at_ >= ext4_detail::COMMIT_DELAY_MS) {
		static_cast<void>(commit_held());
	}
	change_lock_.unlock();
}

bool Ext4Layer::close()
{
	const qos::SpinLock::HoldKeepingInterrupts hold{change_lock_};
	return is_read_only_ || volume_->close(uptime::utc_seconds());
}

bool Ext4Layer::logged(const std::string_view what, const std::string_view path, const std::string_view to,
	const ext4::Result result) const
{
	std::string call{what};
	call += point_;
	const bool is_done = result == ext4::Result::DONE;
	call_log::call(call, path, to, is_done ? "done" : "failed");
	return is_done;
}

std::uint32_t Ext4Layer::write(std::uint32_t, const std::string_view path, const std::uint32_t offset, const std::span<const char> data)
{
	std::uint32_t done = 0;
	const auto most = std::min<std::size_t>(data.size(), NO_SIZE - 1 - std::min(offset, NO_SIZE - 1));	// (what size_of can say)
	const auto result = change([&](ext4::Change &change) {
		return change.write(path, offset, std::as_bytes(data.first(most)), done);
	});
	return result == ext4::Result::DONE || result == ext4::Result::NO_SPACE ? done : NO_SIZE;
}

bool Ext4Layer::create(std::uint32_t, const std::string_view path)
{
	return logged("create in ", path, {}, change([&](ext4::Change &change) { return change.make(path, ext4::FileKind::REGULAR); }));
}

bool Ext4Layer::make_directory(std::uint32_t, const std::string_view path)
{
	return logged("make_directory in ", path, {},
		change([&](ext4::Change &change) { return change.make(path, ext4::FileKind::DIRECTORY); }));
}

bool Ext4Layer::truncate(std::uint32_t, const std::string_view path, const std::uint32_t size)
{
	return change([&](ext4::Change &change) { return change.truncate(path, size); }) == ext4::Result::DONE;
}

bool Ext4Layer::remove(std::uint32_t, const std::string_view path)
{
	return logged("remove in ", path, {}, change([&](ext4::Change &change) { return change.remove(path); }));
}

bool Ext4Layer::rename(std::uint32_t, const std::string_view from, const std::string_view to)
{
	return logged("rename in ", from, to, change([&](ext4::Change &change) { return change.rename(from, to); }));
}

bool Ext4Layer::set_flags(const std::uint32_t program, const std::string_view path, const std::uint32_t flags)
{
	if (is_read_only_ || (flags & ~EXECUTABLE) != 0) {
		return same_flags(*this, program, path, flags);
	}
	const bool is_executable = (flags & EXECUTABLE) != 0;
	return logged(is_executable ? "set executable in " : "set not executable in ", path, {},
		change([&](ext4::Change &change) { return change.set_executable(path, is_executable); }));
}

bool Ext4Layer::attach(std::uint32_t)
{
	return true;
}

void Ext4Layer::forget(std::uint32_t)
{
}

} // namespace fs::layers
