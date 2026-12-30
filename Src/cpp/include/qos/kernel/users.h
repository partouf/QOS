#pragma once

// Whose program it is: the uid, the gid and the further groups a program
// runs with (qos/modules/userenv.h has the accounts; QKernel only keeps
// numbers). Given by a daemon when it starts a program (the system call RUN,
// run::AS_USER), else its starter's, a copy its original's; never changed
// while the program runs. 0, 0 and no further groups for what the kernel or
// a module starts.
#include "qos/qos.h"
#include "qos/spinlock.h"

#include <cstdint>
#include <span>

namespace qos::users {

// The further groups, on the kernel heap: shared by the programs one was
// started from the other
struct Groups;

struct User {
	std::uint32_t uid = 0;
	std::uint32_t gid = 0;
	Groups *groups = nullptr;	// nullptr: none
};

// Guards the counts of Groups' holders. Taken by itself: for finding a
// running program and retaining its user in one step
// (programs::user_of), so that it can't be released in between.
extern constinit SpinLock lock;

// user with room for count further groups, for the caller to fill (groups_of)
// before anyone else sees it; false if the heap has no room
QOS_CALL bool make(std::uint32_t uid, std::uint32_t gid, std::uint32_t count, User &user);
QOS_CALL std::span<std::uint32_t> groups_of(const User &user);

// One more holder of user's groups, and one less (the last frees them)
QOS_CALL User retain(const User &user);
QOS_CALL User retain_locked(const User &user);	// the caller holds lock
QOS_CALL void release(const User &user);

} // namespace qos::users
