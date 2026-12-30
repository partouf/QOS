// An ext4 volume as a layer of the module fs (ext4_layer.h)
#include "layers/ext4_layer.h"

#include "call_log.h"
#include "ext4/ext4_access.h"
#include "ext4/ext4_change.h"
#include "ext4/ext4_reader.h"
#include "ext4/ext4_volume.h"
#include "layers/layer.h"
#include "shared_lock.h"

#include "qos/spinlock.h"
#include "qos/text_line.h"
#include "qos/modules/debug.h"
#include "qos/modules/fs.h"
#include "qos/modules/programs.h"
#include "qos/modules/uptime.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fs::layers::ext4_detail {

constexpr std::uint32_t COMMIT_DELAY_MS = 1000;

// The calling program (the kernel and modules on their own: uid 0, and past all)
ext4::Asker asker()
{
	const auto program = programs::current();
	programs::User user{};
	static_cast<void>(programs::user(program, user));
	ext4::Asker result{programs::clearance(program) <= programs::CLEARANCE_PRIVILEGED_USERS, user.uid, user.gid, {}};
	if (user.group_count != 0) {
		result.further_groups.resize(user.group_count);
		static_cast<void>(programs::user(program, user, result.further_groups));
	}
	return result;
}

// What wanted makes of an inode's mode and owner, if the caller may have it
// so: who passes all anything; the owner the mode, and the group to one the
// owner is in
bool take_wanted(const ext4::Inode &inode, const ext4::Asker &asker, const Ownership &wanted, Ownership &result)
{
	result = {
		wanted.mode == AS_IT_IS ? inode.mode & ext4::PERMISSION_BITS : wanted.mode & ext4::PERMISSION_BITS,
		wanted.user == AS_IT_IS ? inode.user() : wanted.user,
		wanted.group == AS_IT_IS ? inode.group() : wanted.group,
	};
	if (!asker.passes_all && (asker.user != inode.user() || result.user != inode.user()
		|| (result.group != inode.group() && !asker.is_in(result.group)))) {
		return false;
	}
	// a program that runs as its owner doesn't get another one that way
	constexpr std::uint32_t SET_USER_AND_GROUP = 06000;
	const bool has_new_owner = wanted.user != AS_IT_IS || wanted.group != AS_IT_IS;
	if (has_new_owner && wanted.mode == AS_IT_IS && inode.kind() == ext4::FileKind::REGULAR) {
		result.mode &= ~SET_USER_AND_GROUP;
	}
	return true;
}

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

std::uint64_t size_of(const ext4::Node &node)
{
	switch (node.inode.kind()) {
	case ext4::FileKind::REGULAR:
	case ext4::FileKind::LINK: return node.inode.size();
	case ext4::FileKind::DIRECTORY: return NO_SIZE;
	case ext4::FileKind::FIFO:
	case ext4::FileKind::CHARACTER_DEVICE:
	case ext4::FileKind::BLOCK_DEVICE:
	case ext4::FileKind::SOCKET: return 0;
	}
	return NO_SIZE;	// its inode can't be read
}

// Executable: by the asker
Listed entry_of(const ext4::Node &node, const std::string_view name, const ext4::Asker &asker)
{
	auto entry = entry_named(name, type_of(node.inode.kind()), size_of(node));
	entry.modified = node.modified();
	if (entry.type == Type::REGULAR && ext4::allows(node.inode, asker, ext4::MAY_EXECUTE)) {
		entry.flags = EXECUTABLE;
	}
	const auto &inode = node.inode;
	if (inode.mode != 0) {		// else its inode can't be read
		entry.ownership = Ownership{inode.mode & ext4::PERMISSION_BITS, inode.user(), inode.group()};
	}
	return entry;
}

ext4::Result may_write(ext4::Change &change, const std::string_view path, const ext4::Asker &asker)
{
	ext4::Node node;
	switch (change.reach(path, &asker, node)) {
	case ext4::Reached::FOUND: break;
	case ext4::Reached::ABSENT: return ext4::Result::NOT_FOUND;
	case ext4::Reached::REFUSED: return ext4::Result::REFUSED;
	}
	return ext4::allows_contents(node.inode, asker, ext4::MAY_WRITE) ? ext4::Result::DONE : ext4::Result::REFUSED;
}

} // namespace fs::layers::ext4_detail

namespace fs::layers {

Ext4Layer::Ext4Layer(ext4::Volume &volume, const std::string_view point, const bool is_read_only)
	: volume_{&volume}, point_{point}, is_read_only_{is_read_only}
{
}

bool Ext4Layer::status(std::uint32_t, const std::string_view path, Listed &entry)
{
	const auto asker = ext4_detail::asker();
	const SharedLock::Reading reading{volume_->lock()};
	ext4::Node node;
	if (volume_->reach(path, &asker, node) != ext4::Reached::FOUND) {
		return false;
	}
	entry = ext4_detail::entry_of(node, path.substr(path.rfind('/') + 1), asker);
	return true;
}

AccessResult Ext4Layer::access(std::uint32_t, const std::string_view path, const std::uint32_t wanted)
{
	const auto asker = ext4_detail::asker();
	const SharedLock::Reading reading{volume_->lock()};
	ext4::Node node;
	switch (volume_->reach(path, &asker, node)) {
	case ext4::Reached::FOUND: break;
	case ext4::Reached::ABSENT: return AccessResult::NOT_FOUND;
	case ext4::Reached::REFUSED: return AccessResult::REFUSED;
	}
	return ext4::allows(node.inode, asker, wanted) && !((wanted & ext4::MAY_WRITE) != 0 && is_read_only_)
		? AccessResult::ALLOWED : AccessResult::REFUSED;
}

std::uint32_t Ext4Layer::read(std::uint32_t, const std::string_view path, const std::uint64_t offset, const std::span<char> buffer)
{
	const auto asker = ext4_detail::asker();
	const SharedLock::Reading reading{volume_->lock()};
	ext4::Node node;
	std::uint32_t done = 0;
	return volume_->reach(path, &asker, node) == ext4::Reached::FOUND && ext4_detail::size_of(node) != NO_SIZE
		&& ext4::allows_contents(node.inode, asker, ext4::MAY_READ) && volume_->read(node, offset, buffer, done) ? done : FAILED;
}

bool Ext4Layer::entry(std::uint32_t, const std::string_view directory, const std::uint32_t index, Listed &entry)
{
	const auto asker = ext4_detail::asker();
	const SharedLock::Reading reading{volume_->lock()};
	ext4::Node node;
	if (volume_->reach(directory, &asker, node) != ext4::Reached::FOUND || !ext4::allows(node.inode, asker, ext4::MAY_READ)) {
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
	entry = ext4_detail::entry_of(found, name, asker);
	return true;
}

std::uint32_t Ext4Layer::target(std::uint32_t, const std::string_view path, const std::span<char> out)
{
	const auto asker = ext4_detail::asker();
	const SharedLock::Reading reading{volume_->lock()};
	ext4::Node node;
	std::string target;
	if (volume_->reach(path, &asker, node) != ext4::Reached::FOUND || !volume_->target(node, target)) {
		return FAILED;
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

std::uint32_t Ext4Layer::write(std::uint32_t, const std::string_view path, const std::uint64_t offset, const std::span<const char> data)
{
	std::uint32_t done = 0;
	const auto asker = ext4_detail::asker();
	const auto result = change([&](ext4::Change &change) {
		const auto allowed = ext4_detail::may_write(change, path, asker);
		return allowed == ext4::Result::DONE ? change.write(path, offset, std::as_bytes(data), done) : allowed;
	});
	return result == ext4::Result::DONE || result == ext4::Result::NO_SPACE ? done : FAILED;
}

ext4::Result Ext4Layer::make(const std::string_view path, const ext4::FileKind kind)
{
	const auto asker = ext4_detail::asker();
	return change([&](ext4::Change &change) {
		const auto allowed = ext4::may_make(change, path, asker);
		return allowed == ext4::Result::DONE ? change.make(path, kind, {asker.user, asker.group}) : allowed;
	});
}

bool Ext4Layer::create(std::uint32_t, const std::string_view path)
{
	return logged("create in ", path, {}, make(path, ext4::FileKind::REGULAR));
}

bool Ext4Layer::make_directory(std::uint32_t, const std::string_view path)
{
	return logged("make_directory in ", path, {}, make(path, ext4::FileKind::DIRECTORY));
}

bool Ext4Layer::truncate(std::uint32_t, const std::string_view path, const std::uint64_t size)
{
	const auto asker = ext4_detail::asker();
	return change([&](ext4::Change &change) {
		const auto allowed = ext4_detail::may_write(change, path, asker);
		return allowed == ext4::Result::DONE ? change.truncate(path, size) : allowed;
	}) == ext4::Result::DONE;
}

bool Ext4Layer::remove(std::uint32_t, const std::string_view path)
{
	const auto asker = ext4_detail::asker();
	return logged("remove in ", path, {}, change([&](ext4::Change &change) {
		const auto allowed = ext4::may_remove(change, path, asker);
		return allowed == ext4::Result::DONE ? change.remove(path) : allowed;
	}));
}

bool Ext4Layer::rename(std::uint32_t, const std::string_view from, const std::string_view to)
{
	const auto asker = ext4_detail::asker();
	return logged("rename in ", from, to, change([&](ext4::Change &change) {
		const auto allowed = ext4::may_rename(change, from, to, asker);
		return allowed == ext4::Result::DONE ? change.rename(from, to) : allowed;
	}));
}

bool Ext4Layer::set_flags(const std::uint32_t program, const std::string_view path, const std::uint32_t flags)
{
	if (is_read_only_ || (flags & ~EXECUTABLE) != 0) {
		return same_flags(*this, program, path, flags);
	}
	const bool is_executable = (flags & EXECUTABLE) != 0;
	const auto asker = ext4_detail::asker();
	return logged(is_executable ? "set executable in " : "set not executable in ", path, {}, change([&](ext4::Change &change) {
		ext4::Node node;
		return change.reach(path, &asker, node) == ext4::Reached::FOUND && asker.has_as_own(node.inode)
			? change.set_executable(path, is_executable) : ext4::Result::REFUSED;
	}));
}

OwnershipResult Ext4Layer::set_ownership(const std::string_view path, const Ownership &wanted)
{
	bool may_have = true;
	const auto asker = ext4_detail::asker();
	const auto result = change([&](ext4::Change &change) {
		ext4::Node node;
		const auto reached = change.reach(path, &asker, node);
		if (reached == ext4::Reached::ABSENT) {
			return ext4::Result::NOT_FOUND;
		}
		Ownership whole;
		may_have = reached == ext4::Reached::FOUND && ext4_detail::take_wanted(node.inode, asker, wanted, whole);
		return may_have ? change.set_ownership(path, whole.mode, {whole.user, whole.group}) : ext4::Result::REFUSED;
	});
	logged("set ownership in ", path, {}, result);
	if (result == ext4::Result::DONE) {
		return OwnershipResult::DONE;
	}
	return result == ext4::Result::NOT_FOUND ? OwnershipResult::NOT_FOUND
		: may_have ? OwnershipResult::FAILED : OwnershipResult::NOT_THE_CALLERS;
}

std::optional<LinkOnPath> Ext4Layer::link_on(const std::string_view path, const bool is_last_too)
{
	const auto asker = ext4_detail::asker();
	const SharedLock::Reading reading{volume_->lock()};
	LinkOnPath link;
	if (!volume_->link_on(path, &asker, is_last_too, link.end, link.target)) {
		return std::nullopt;
	}
	return link;
}

LinkResult Ext4Layer::make_link(const std::string_view path, const std::string_view target)
{
	const auto asker = ext4_detail::asker();
	const auto result = change([&](ext4::Change &change) {
		const auto allowed = ext4::may_make(change, path, asker);
		return allowed == ext4::Result::DONE ? change.make_link(path, target, {asker.user, asker.group}) : allowed;
	});
	logged("make_link in ", path, target, result);
	switch (result) {
	case ext4::Result::DONE: return LinkResult::MADE;
	case ext4::Result::EXISTS: return LinkResult::EXISTS;
	case ext4::Result::NOT_FOUND: return LinkResult::NO_DIRECTORY;
	case ext4::Result::REFUSED:
	case ext4::Result::NO_SPACE:
	case ext4::Result::FAILED: break;
	}
	return LinkResult::REFUSED;
}

bool Ext4Layer::attach(std::uint32_t)
{
	return true;
}

void Ext4Layer::forget(std::uint32_t)
{
}

} // namespace fs::layers
