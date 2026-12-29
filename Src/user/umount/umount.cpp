// umount NAME: the volume mounted at NAME by etc/mounts.conf or sbin/mount
// gone for every program, until it is mounted again (fs::unmount_volume).
// The data partition stays. Needs clearance 3 or lower. Exits with 0, 1 if
// nothing is mounted there, 2 for wrong arguments, 3 if refused.
#include "qos/modules/fs.h"
#include "qos/modules/programs.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

int main()
{
	const auto arguments = qos::runtime::arguments();
	if (arguments.size() != 1) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: umount NAME");
		return 2;
	}
	if (qos::runtime::clearance() > programs::CLEARANCE_PRIVILEGED_USERS) {
		qos::runtime::println(qos::runtime::stream::err(), "umount: unmounting requires clearance {}; this program has clearance {}",
			programs::CLEARANCE_PRIVILEGED_USERS, qos::runtime::clearance());
		return 3;
	}
	switch (fs::unmount_volume(arguments[0])) {
	case fs::MountResult::DONE:
		return 0;
	case fs::MountResult::NOT_MOUNTED:
		qos::runtime::println(qos::runtime::stream::err(), "umount: nothing is mounted at {}", arguments[0]);
		return 1;
	default:
		qos::runtime::println(qos::runtime::stream::err(), "umount: {} can't be unmounted", arguments[0]);
		return 3;
	}
}
