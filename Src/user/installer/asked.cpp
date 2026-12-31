#include "asked.h"

#include "boot_volume.h"
#include "layout.h"
#include "network.h"
#include "questions.h"
#include "running.h"

#include "../accounts/changes.h"
#include "../accounts/home.h"
#include "../mount/mounts_file.h"
#include "../mount/partition_ids.h"
#include "../mount/saving.h"
#include "unneeded_modules.h"

#include "qos/modules/ata.h"
#include "qos/modules/fs.h"
#include "qos/modules/programs.h"
#include "qos/modules/randomness.h"
#include "qos/modules/userenv.h"
#include "qos/runtime/format.h"
#include "qos/runtime/print.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace std::literals;

namespace installer::asked::detail {

constexpr int INSTALLED = 0;
constexpr int FAILED = 1;
constexpr std::string_view PROGRAM = "installer";
constexpr std::string_view CONFIRMATION = "erase";
constexpr std::string_view SUDO_KEY = "etc/sudo_key";
constexpr std::string_view CERTIFICATES = "etc/cacert.pem";	// only on the CD (tools/make_survey_disk.sh)

// Not another disk's: etc/mounts.conf finds the disk by it
std::optional<std::uint32_t> new_signature()
{
	for (;;) {
		std::uint32_t signature = 0;
		if (!randomness::fill(std::span{reinterpret_cast<char *>(&signature), sizeof(signature)})) {
			return std::nullopt;
		}
		bool is_taken = signature == 0;
		for (std::uint32_t number = 0; number < ata::DISKS; ++number) {
			ata::Table table;
			is_taken = is_taken || (ata::table(static_cast<ata::Disk>(number), table) && table.disk_signature == signature);
		}
		if (!is_taken) {
			return signature;
		}
	}
}

void show(const questions::Answers &answers)
{
	qos::runtime::println("\nDisk {} after this:", answers.disk);
	qos::runtime::println("  1  {:>6}  QOS     /", layout::size_text(layout::FIRST_FREE));
	for (std::size_t i = 0; i < answers.volumes.size(); ++i) {
		const auto &volume = answers.volumes[i];
		qos::runtime::println("  {}  {:>6}  {:<6}  {}", i + 2, layout::size_text(volume.sectors), layout::name_of(volume.file_system),
			volume.name.empty() ? "not mounted"s : "/" + volume.name);
	}
	for (const auto &partition : answers.kept) {
		qos::runtime::println("Kept from another disk: /{} ({})", partition.name, partition.id);
	}
	qos::runtime::println("User: {}", answers.user);
	qos::runtime::println("\nEVERYTHING THAT IS ON DISK {} NOW IS LOST{}.", answers.disk,
		answers.table.count != 0 ? fmt::format(", its {} partition{} too", answers.table.count, answers.table.count == 1 ? "" : "s") : ""s);
}

// The new partitions with their file systems, mounted, and the lines for
// etc/mounts.conf
bool make_volumes(const questions::Answers &answers)
{
	const auto disk = static_cast<ata::Disk>(answers.disk);
	auto mounts = saving::mounts();
	ata::Table table;
	if (!mounts || !ata::table(disk, table)) {
		return false;
	}
	for (std::size_t i = 0; i < answers.volumes.size(); ++i) {
		const auto &volume = answers.volumes[i];
		ata::Partition partition;
		if (!ata::partition(disk, static_cast<std::uint32_t>(i + 1), partition)
			|| !running::ran("sbin/mkfs"sv, {"-t"sv, layout::name_of(volume.file_system), std::to_string(answers.disk), std::to_string(partition.number)},
				programs::CLEARANCE_PRIVILEGED_USERS)) {
			return false;
		}
		if (volume.name.empty()) {
			continue;
		}
		const auto id = partition_ids::id_of(disk, table, partition);
		if (fs::mount_volume(volume.name, id) != fs::MountResult::DONE) {
			qos::runtime::println("installer: the new partition {} can't be mounted", partition.number);
			return false;
		}
		*mounts = mounts_file::with(*mounts, volume.name, id);
	}
	for (const auto &partition : answers.kept) {
		// only the homes' is needed now
		if (partition.name == layout::DATA
			&& (!ata::allow_writes(partition.disk) || fs::mount_volume(partition.name, partition.id) != fs::MountResult::DONE)) {
			qos::runtime::println("installer: /{} can't be mounted", partition.name);
			return false;
		}
		*mounts = mounts_file::with(*mounts, partition.name, partition.id);
	}
	if (!saving::replace_mounts(*mounts)) {
		qos::runtime::println("installer: /{} can't be written", fs::MOUNTS_FILE);
		return false;
	}
	return true;
}

// The certificate authorities HTTPS trusts, from the CD's volume to where
// OpenSSL and curl look: /etc/ssl/cert.pem, through a link, as QOS's own etc has no
// directories
bool place_certificates()
{
	constexpr auto CLEARANCE = programs::CLEARANCE_PRIVILEGED_USERS;
	if (!running::ran("sbin/mkdir"sv, {"-p"sv, "/data/etc/ssl"sv}, CLEARANCE)
		|| !running::ran("sbin/cp"sv, {"/etc/cacert.pem"sv, "/data/etc/ssl/cert.pem"sv}, CLEARANCE)
		|| !running::ran("bin/ln"sv, {"-s"sv, "/data/etc/ssl"sv, "/etc/ssl"sv}, CLEARANCE) || !fs::remove(CERTIFICATES)) {
		qos::runtime::println("installer: the certificates for HTTPS can't be put in /data/etc/ssl");
		return false;
	}
	return true;
}

bool make_user(const questions::Answers &answers)
{
	userenv::User user;
	if (!accounts::is_done(PROGRAM, answers.user, userenv::add_user(answers.user, userenv::NO_ID, userenv::NO_ID))
		|| !userenv::find_user(answers.user, user)
		|| !accounts::is_done(PROGRAM, answers.user, userenv::set_user_text(user.uid, userenv::UserText::PASSWORD, answers.password_hash))) {
		return false;
	}
	const auto home = accounts::text_of(user.uid, userenv::UserText::HOME);
	if (const auto why = accounts::make_home(home, user); !why.empty()) {
		accounts::report(PROGRAM, home, why);
		return false;
	}
	qos::runtime::println("installer: user {}, home {}", answers.user, home);
	return true;
}

// Its passphrase is shown here, once (sbin/sudokey)
bool make_sudo_key()
{
	qos::runtime::println("\nThe sudo passphrase is not your password: sudo asks for it when something needs more rights.");
	if (fs::exists(SUDO_KEY) || !running::ran("sbin/sudokey"sv, {}, programs::CLEARANCE_DAEMONS)) {
		qos::runtime::println("installer: no sudo key made");
		return false;
	}
	while (true) {
		const auto answer = questions::line("Write it down now, then type yes"sv);
		if (!answer || *answer == "yes") {
			return true;
		}
	}
}

// Left in good order on their disks
bool unmount(const questions::Answers &answers)
{
	bool are_all = fs::commit_all();
	fs::MountedVolume volume;
	const auto is_ours = [&](const std::string &name) {
		return std::ranges::any_of(answers.volumes, [&](const auto &one) { return one.name == name; })
			|| std::ranges::any_of(answers.kept, [&](const auto &one) { return one.name == name; });
	};
	for (std::uint32_t index = 0; fs::mounted_volume(index, volume, {}, {});) {
		std::string name(volume.name_length, '\0');
		if (!fs::mounted_volume(index, volume, name, {}) || !is_ours(name) || fs::unmount_volume(name) != fs::MountResult::DONE) {
			are_all = are_all && !is_ours(name);
			++index;
		}
	}
	return are_all;
}

bool carry_out(const questions::Answers &answers, const std::uint32_t volume_sectors)
{
	const auto entries = layout::entries_of(answers.volumes, answers.table.disk_sectors);
	const auto signature = new_signature();
	if (!entries || !signature) {
		return false;
	}
	if (!ata::allow_writes(static_cast<ata::Disk>(answers.disk))) {
		qos::runtime::println("installer: disk {} can't be written: its driver only reads", answers.disk);
		return false;
	}
	return boot_volume::write_table(answers.disk, answers.table, *signature, *entries) && make_volumes(answers) && place_certificates() && make_user(answers)
		&& make_sudo_key() && boot_volume::remove_cd_programs() && unneeded_modules::leave_out() && unmount(answers)
		&& boot_volume::write(answers.disk, answers.table, volume_sectors, *signature, *entries);
}

} // namespace installer::asked::detail

namespace installer::asked {

int install()
{
	fs::Root root{};
	if (!fs::root(root) || root.kind != fs::RootKind::QOS_MEMORY) {
		qos::runtime::println("installer: QOS wasn't booted from a disk in memory (the CD): nothing to install from");
		return detail::FAILED;
	}
	qos::runtime::println("\nInstalling QOS. No disk is written until you say so at the end.\n"
		"Enter takes what is between [ ].\n");
	if (!network::set_up()) {
		return detail::FAILED;
	}
	std::optional<questions::Answers> answers;
	for (bool is_confirmed = false; !is_confirmed;) {
		qos::runtime::println("");
		answers = questions::ask();
		if (!answers) {
			return detail::FAILED;
		}
		detail::show(*answers);
		const auto confirmation = questions::line(fmt::format("Type {} to go on; anything else starts over", detail::CONFIRMATION));
		if (!confirmation) {
			return detail::FAILED;
		}
		is_confirmed = *confirmation == detail::CONFIRMATION;
	}
	if (!detail::carry_out(*answers, root.sectors)) {
		qos::runtime::println("\nNOT INSTALLED: the lines above say what failed. Disk {} doesn't boot. Restart to begin again.", answers->disk);
		return detail::FAILED;
	}
	qos::runtime::println("\nQOS is installed on disk {}. Take the CD out, then log in as {} after the restart.", answers->disk, answers->user);
	static_cast<void>(questions::line("Press Enter to restart"sv));
	return running::ran("sbin/reboot"sv, {}, programs::CLEARANCE_PRIVILEGED_USERS) ? detail::INSTALLED : detail::FAILED;
}

} // namespace installer::asked
