#include "questions.h"

#include "../accounts/password_hash.h"
#include "../fdisk/partition_types.h"
#include "../mount/partition_ids.h"
#include "../sudo/passphrase.h"

#include "qos/modules/fs.h"
#include "qos/runtime/format.h"
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

#include <algorithm>
#include <cstddef>

using namespace std::literals;

namespace installer::questions::detail {

struct Disk {
	std::uint32_t number;
	ata::Table table;
	std::string model;
};

std::vector<Disk> disks()
{
	std::vector<Disk> found;
	for (std::uint32_t number = 0; number < ata::DISKS; ++number) {
		const auto disk = static_cast<ata::Disk>(number);
		ata::Table table;
		if (ata::sectors(disk) == 0 || !ata::table(disk, table)) {
			continue;
		}
		std::string model(64, '\0');
		model.resize(std::min<std::size_t>(ata::model(disk, model), model.size()));
		found.push_back({number, table, model});
	}
	return found;
}

std::vector<ata::Partition> partitions_of(const Disk &disk)
{
	std::vector<ata::Partition> partitions;
	ata::Partition partition;
	for (std::uint32_t index = 0; ata::partition(static_cast<ata::Disk>(disk.number), index, partition); ++index) {
		partitions.push_back(partition);
	}
	return partitions;
}

// "linux", or its name on a GPT
std::string kind_of(const ata::Table &table, const ata::Partition &partition)
{
	if (table.scheme == ata::Scheme::GPT && partition.name_length != 0) {
		return fmt::format("\"{}\"", std::string_view{partition.name, partition.name_length});
	}
	const auto name = table.scheme == ata::Scheme::GPT ? fdisk::partition_types::gpt_name(partition.type_guid)
		: fdisk::partition_types::mbr_name(partition.mbr_type);
	return name.empty() ? "(unknown)"s : std::string{name};
}

void show(const Disk &disk)
{
	qos::runtime::println("  disk {}: {}, {}", disk.number, disk.model, layout::size_text(disk.table.disk_sectors));
	for (const auto &partition : partitions_of(disk)) {
		qos::runtime::println("    partition {}: {} {}", partition.number, layout::size_text(partition.sectors), kind_of(disk.table, partition));
	}
}

std::optional<Disk> ask_disk(const std::vector<Disk> &found)
{
	qos::runtime::println("Disks:");
	for (const auto &disk : found) {
		show(disk);
	}
	for (;;) {
		const auto answer = line("Install on disk"sv, found.size() == 1 ? std::to_string(found.front().number) : ""s);
		if (!answer) {
			return std::nullopt;
		}
		const auto chosen = std::ranges::find_if(found, [&](const Disk &disk) { return std::to_string(disk.number) == *answer; });
		if (answer->empty()) {
			continue;
		}
		if (chosen == found.end()) {
			qos::runtime::println("There is no disk \"{}\" in the list above.", *answer);
		} else if (ata::block_sectors(static_cast<ata::Disk>(chosen->number)) != 1) {
			qos::runtime::println("Disk {} has blocks of more than 512 bytes: QOS can't start from it yet.", *answer);
		} else if (chosen->table.disk_sectors < layout::FIRST_FREE + layout::LEAST_SECTORS) {
			qos::runtime::println("Disk {} is too small: it takes {}.", *answer, layout::size_text(layout::FIRST_FREE + layout::LEAST_SECTORS));
		} else {
			return *chosen;
		}
	}
}

std::optional<bool> ask_yes(const std::string_view question)
{
	for (;;) {
		const auto answer = line(fmt::format("{} (y/n)", question), "y"sv);
		if (!answer) {
			return std::nullopt;
		}
		if (*answer == "y" || *answer == "yes") {
			return true;
		}
		if (*answer == "n" || *answer == "no") {
			return false;
		}
	}
}

// Where a volume is mounted; empty: nowhere. used: the names there are already
std::optional<std::string> ask_name(const std::string_view question, const std::string_view proposal, const std::vector<std::string> &used)
{
	for (;;) {
		auto name = line(question, proposal);
		if (!name || name->empty() || *name == "-") {
			return name ? std::optional{std::string{}} : std::nullopt;
		}
		if (name->starts_with('/')) {
			name->erase(0, 1);
		}
		if (!layout::is_mount_name(*name)) {
			qos::runtime::println("A name is 1 to 15 letters, digits, - and _.");
		} else if (std::ranges::contains(used, *name) || fs::exists(*name)) {
			qos::runtime::println("/{} is taken.", *name);
		} else {
			return name;
		}
	}
}

std::optional<std::uint64_t> ask_size(const std::string_view question, const bool is_first)
{
	for (;;) {
		const auto answer = line(question, is_first ? "rest"sv : ""sv);
		if (!answer) {
			return std::nullopt;
		}
		if (const auto sectors = layout::sectors_in(*answer)) {
			return sectors;
		}
		qos::runtime::println("A size is a number with M, G or T, such as 200G, or rest.");
	}
}

std::optional<layout::FileSystem> ask_file_system()
{
	for (;;) {
		const auto answer = line("  file system, ext4 or fat32"sv, "ext4"sv);
		if (!answer) {
			return std::nullopt;
		}
		if (const auto file_system = layout::file_system_in(*answer)) {
			return file_system;
		}
	}
}

std::vector<std::string> names_of(const std::vector<layout::Volume> &volumes, const std::vector<Kept> &kept)
{
	std::vector<std::string> names;
	for (const auto &volume : volumes) {
		names.push_back(volume.name);
	}
	for (const auto &partition : kept) {
		names.push_back(partition.name);
	}
	return names;
}

std::optional<std::vector<layout::Volume>> ask_own_volumes(const std::uint64_t disk_sectors, const std::vector<Kept> &kept)
{
	std::vector<layout::Volume> volumes;
	while (volumes.size() < layout::MOST_VOLUMES && (volumes.empty() || volumes.back().sectors != 0)) {
		if (!volumes.empty()) {
			const auto is_more = ask_yes("Another partition?"sv);
			if (!is_more) {
				return std::nullopt;
			}
			if (!*is_more) {
				break;
			}
		}
		const auto number = volumes.size() + 2;	// (QOS's own is 1)
		const auto sectors = ask_size(fmt::format("Partition {}: size, such as 200G, or rest", number), volumes.empty());
		if (!sectors) {
			return std::nullopt;
		}
		volumes.push_back({*sectors, layout::FileSystem::EXT4, {}});
		if (!layout::entries_of(volumes, disk_sectors)) {
			qos::runtime::println("That doesn't fit: a partition is at least {}, and QOS has the first {}.",
				layout::size_text(layout::LEAST_SECTORS), layout::size_text(layout::FIRST_FREE));
			volumes.pop_back();
			continue;
		}
		const auto file_system = ask_file_system();
		if (!file_system) {
			return std::nullopt;
		}
		volumes.back().file_system = *file_system;
		const auto used = names_of(volumes, kept);
		const auto name = ask_name("  mounted at (a name; - for nowhere)"sv, std::ranges::contains(used, layout::DATA) ? ""sv : layout::DATA, used);
		if (!name) {
			return std::nullopt;
		}
		volumes.back().name = *name;
	}
	return volumes;
}

std::optional<std::vector<layout::Volume>> ask_volumes(const std::uint64_t disk_sectors, const std::vector<Kept> &kept)
{
	const bool has_data = std::ranges::contains(names_of({}, kept), layout::DATA);
	if (!has_data) {
		const std::vector<layout::Volume> proposal{{0, layout::FileSystem::EXT4, std::string{layout::DATA}}};
		qos::runtime::println("\nQOS itself takes the first {} of the disk. The rest can be one ext4 partition, mounted at /{}\n"
			"(packages and the users' homes are there).", layout::size_text(layout::FIRST_FREE), layout::DATA);
		const auto is_taken = ask_yes("Do it like that?"sv);
		if (!is_taken) {
			return std::nullopt;
		}
		if (*is_taken) {
			return proposal;
		}
	}
	for (;;) {
		auto volumes = ask_own_volumes(disk_sectors, kept);
		if (!volumes || std::ranges::contains(names_of(*volumes, kept), layout::DATA)) {
			return volumes;
		}
		qos::runtime::println("One has to be mounted at /{}: packages and the users' homes are there. Once more:", layout::DATA);
	}
}

std::optional<std::vector<Kept>> ask_kept(const std::vector<Disk> &found, const std::uint32_t target)
{
	std::vector<Kept> kept;
	for (const auto &disk : found) {
		for (const auto &partition : disk.number != target ? partitions_of(disk) : std::vector<ata::Partition>{}) {
			for (;;) {
				const auto name = ask_name(fmt::format("Disk {} partition {} ({} {}) stays as it is. Mounted at (a name; Enter for nowhere)",
					disk.number, partition.number, layout::size_text(partition.sectors), kind_of(disk.table, partition)), {}, names_of({}, kept));
				if (!name) {
					return std::nullopt;
				}
				if (name->empty()) {
					break;
				}
				// tried now, while nothing is written yet
				const auto id = partition_ids::id_of(static_cast<ata::Disk>(disk.number), disk.table, partition);
				if (fs::mount_volume(*name, id + " read-only") == fs::MountResult::DONE) {
					static_cast<void>(fs::unmount_volume(*name));
					kept.push_back({static_cast<ata::Disk>(disk.number), id, *name});
					break;
				}
				qos::runtime::println("It can't be mounted: no FAT or ext4 volume QOS can use.");
			}
		}
	}
	return kept;
}

std::optional<std::string> ask_user()
{
	for (;;) {
		const auto name = line("Your user name"sv);
		if (!name) {
			return std::nullopt;
		}
		if (layout::is_user_name(*name)) {
			return name;
		}
		qos::runtime::println("A name is 1 to 8 of a-z, 0-9, - and _, a letter or _ first, and not root.");
	}
}

// Asked twice; what is kept is its hash
std::optional<std::string> ask_password(const std::string &user)
{
	for (;;) {
		std::string left_over;
		auto password = sudo::passphrase::ask(fmt::format("Password for {} (not shown): ", user), left_over);
		auto second = password ? sudo::passphrase::ask("Again: ", left_over) : std::nullopt;
		if (!password || !second) {
			return std::nullopt;
		}
		const bool is_good = *password == *second && !password->empty();
		const auto hash = is_good ? accounts::password_hash::make(*password) : std::nullopt;
		sudo::passphrase::forget(*password);
		sudo::passphrase::forget(*second);
		if (hash) {
			return hash;
		}
		qos::runtime::println("{}", is_good ? "No randomness or no memory for it." : "Empty, or the two weren't the same.");
	}
}

} // namespace installer::questions::detail

namespace installer::questions {

std::optional<std::string> line(const std::string_view prompt, const std::string_view proposal)
{
	// (the error stream: shown at once, without the end of a line)
	qos::runtime::print(qos::runtime::stream::err(), "{}{}: ", prompt, proposal.empty() ? std::string{} : fmt::format(" [{}]", proposal));
	std::string text;
	do {
		char buffer[256];
		const auto got = qos::runtime::stream::in().read(buffer);
		if (got == 0) {
			return std::nullopt;
		}
		text.append(buffer, got);
	} while (!text.ends_with('\n'));
	const auto start = text.find_first_not_of(" \t\r\n");
	if (start == std::string::npos) {
		return std::string{proposal};
	}
	return text.substr(start, text.find_last_not_of(" \t\r\n") - start + 1);
}

std::optional<Answers> ask()
{
	const auto found = detail::disks();
	if (found.empty()) {
		qos::runtime::println("There is no disk QOS can use (it knows IDE and SATA in AHCI mode).");
		return std::nullopt;
	}
	const auto disk = detail::ask_disk(found);
	if (!disk) {
		return std::nullopt;
	}
	auto kept = detail::ask_kept(found, disk->number);
	if (!kept) {
		return std::nullopt;
	}
	auto volumes = detail::ask_volumes(disk->table.disk_sectors, *kept);
	if (!volumes) {
		return std::nullopt;
	}
	qos::runtime::println("");
	auto user = detail::ask_user();
	auto hash = user ? detail::ask_password(*user) : std::nullopt;
	if (!hash) {
		return std::nullopt;
	}
	return Answers{disk->number, disk->table, std::move(*volumes), std::move(*kept), std::move(*user), std::move(*hash)};
}

} // namespace installer::questions
