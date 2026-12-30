#include "qos/kernel/users.h"

#include "qos/kernel/heap.h"

#include <cstdint>
#include <limits>
#include <span>

namespace qos::users {

struct Groups {
	std::uint32_t holders;
	std::uint32_t count;	// gids, right after this
};

constinit SpinLock lock;

QOS_CALL bool make(const std::uint32_t uid, const std::uint32_t gid, const std::uint32_t count, User &user)
{
	user = User{uid, gid, nullptr};
	if (count == 0) {
		return true;
	}
	if (count > (std::numeric_limits<std::uint32_t>::max() - sizeof(Groups)) / sizeof(std::uint32_t)) {
		return false;
	}
	user.groups = static_cast<Groups *>(heap::allocate(sizeof(Groups) + count * sizeof(std::uint32_t)));
	if (user.groups == nullptr) {
		return false;
	}
	*user.groups = Groups{1, count};
	return true;
}

QOS_CALL std::span<std::uint32_t> groups_of(const User &user)
{
	return user.groups == nullptr ? std::span<std::uint32_t>{}
		: std::span{reinterpret_cast<std::uint32_t *>(user.groups + 1), user.groups->count};
}

QOS_CALL User retain_locked(const User &user)
{
	if (user.groups != nullptr) {
		++user.groups->holders;
	}
	return user;
}

QOS_CALL User retain(const User &user)
{
	const SpinLock::Hold hold{lock};
	return retain_locked(user);
}

QOS_CALL void release(const User &user)
{
	if (user.groups == nullptr) {
		return;
	}
	{
		const SpinLock::Hold hold{lock};
		if (--user.groups->holders != 0) {
			return;
		}
	}
	heap::free(user.groups);
}

} // namespace qos::users
