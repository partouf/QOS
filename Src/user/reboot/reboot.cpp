// reboot: restarts the machine, after putting everything written so far on
// the disks (fs::commit_all, ata::flush_all, then acpi::restart). Needs group 3 or lower
// (sudo reboot). Doesn't return on success; exits with 2 for arguments, 3 if
// refused.
#include "qos/modules/acpi.h"
#include "qos/modules/ata.h"
#include "qos/modules/fs.h"
#include "qos/modules/programs.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

int main()
{
	if (!qos::runtime::arguments().empty()) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: reboot");
		return 2;
	}
	if (qos::runtime::group() > programs::GROUP_PRIVILEGED_USERS) {
		qos::runtime::println(qos::runtime::stream::err(), "reboot: only privileged users (group {} or lower): sudo reboot",
			programs::GROUP_PRIVILEGED_USERS);
		return 3;
	}
	qos::runtime::println("reboot: restarting");
	if (!fs::commit_all()) {
		qos::runtime::println(qos::runtime::stream::err(), "reboot: a volume's last changes didn't reach its disk; restarting anyway");
	}
	if (!ata::flush_all()) {
		qos::runtime::println(qos::runtime::stream::err(), "reboot: a disk didn't flush; restarting anyway");
	}
	acpi::restart();
	return 0;
}
