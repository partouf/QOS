// umount [--save] NAME: the volume mounted at NAME by etc/mounts.conf or
// sbin/mount gone for every program (fs::unmount_volume), until it is mounted
// again; with --save its line in etc/mounts.conf too, so it isn't at the next
// boot (also when it isn't mounted now).
// Needs clearance 3 or lower. Exits with 0, 1 if nothing is mounted there (nor
// saved), 2 for wrong arguments, 3 if refused or not saved.
#include "../mount/mounts_file.h"
#include "../mount/saving.h"

#include "qos/modules/fs.h"
#include "qos/modules/programs.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <string_view>

namespace umount::detail {

constexpr int NOT_FOUND = 1;
constexpr int WRONG_ARGUMENTS = 2;
constexpr int REFUSED = 3;

int forget(const std::string_view name, const bool was_mounted)
{
	const auto text = saving::mounts();
	if (text && !mounts_file::has(*text, name)) {
		if (!was_mounted) {
			qos::runtime::println(qos::runtime::stream::err(), "umount: {} is neither mounted nor in /{}", name, fs::MOUNTS_FILE);
		}
		return was_mounted ? 0 : NOT_FOUND;
	}
	if (!text || !saving::replace_mounts(mounts_file::without(*text, name))) {
		qos::runtime::println(qos::runtime::stream::err(), "umount: /{} can't be changed: {} is mounted again at the next boot",
			fs::MOUNTS_FILE, name);
		return REFUSED;
	}
	return 0;
}

} // namespace umount::detail

int main()
{
	namespace detail = umount::detail;
	const auto arguments = qos::runtime::arguments();
	const bool is_saving = !arguments.empty() && arguments[0] == "--save";
	if (arguments.size() != (is_saving ? 2 : 1)) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: umount [--save] NAME    --save: not mounted at the next boot either");
		return detail::WRONG_ARGUMENTS;
	}
	const std::string_view name = arguments[is_saving ? 1 : 0];
	if (qos::runtime::clearance() > programs::CLEARANCE_PRIVILEGED_USERS) {
		qos::runtime::println(qos::runtime::stream::err(), "umount: unmounting requires clearance {}; this program has clearance {}",
			programs::CLEARANCE_PRIVILEGED_USERS, qos::runtime::clearance());
		return detail::REFUSED;
	}
	switch (fs::unmount_volume(name)) {
	case fs::MountResult::DONE:
		return is_saving ? detail::forget(name, true) : 0;
	case fs::MountResult::NOT_MOUNTED:
		if (is_saving) {
			return detail::forget(name, false);
		}
		qos::runtime::println(qos::runtime::stream::err(), "umount: nothing is mounted at {}", name);
		return detail::NOT_FOUND;
	default:
		qos::runtime::println(qos::runtime::stream::err(), "umount: {} can't be unmounted", name);
		return detail::REFUSED;
	}
}
