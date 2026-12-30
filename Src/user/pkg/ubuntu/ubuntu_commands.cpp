// pkg's commands for Ubuntu's packages (see ubuntu_commands.h)
#include "ubuntu_commands.h"
#include "../cache.h"
#include "../files.h"
#include "../installing.h"
#include "../layout.h"
#include "deb_installer.h"
#include "debian_versions.h"
#include "dpkg_database.h"
#include "from_qos.h"
#include "list_store.h"
#include "rooted_paths.h"
#include "stanzas.h"
#include "ubuntu_resolver.h"

#include "qos/modules/fs.h"
#include "qos/runtime/format.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

#include <algorithm>
#include <charconv>

namespace pkg::ubuntu::commands::detail {

constexpr int DONE = 0;
constexpr int FAILED = 1;
constexpr std::string_view ROOT = "data/linux/";

void say_problem(const std::string_view text)
{
	qos::runtime::println(qos::runtime::stream::err(), "pkg: {}", text);
}

bool is_locked(const Access access)
{
	const auto cache = Cache::open(access);
	if (!cache) {
		say_problem(cache.error());
	}
	return cache.has_value();
}

std::uint64_t number_in(const std::string_view stanza, const std::string_view name)
{
	const auto text = field(stanza, name);
	std::uint64_t number = 0;
	std::from_chars(text.data(), text.data() + text.size(), number);
	return number;
}

// The first line of its description
std::string_view summary_of(const std::string_view stanza)
{
	const auto description = field(stanza, "Description");
	return description.substr(0, description.find('\n'));
}

std::string megabytes(const std::uint64_t bytes)
{
	return fmt::format("{:.1f} MB", static_cast<double>(bytes) / 1e6);
}

std::string joined(const std::vector<std::string> &names, const std::string_view prefix)
{
	std::string text;
	for (const auto &name : names) {
		text += " " + std::string{prefix} + name;
	}
	return text;
}

void say_warnings(const std::vector<std::string> &warnings)
{
	std::ranges::for_each(warnings, say_problem);
}

// What the steps need of QOS's packages (the C library) installed first
bool has_qos_packages(const Context &context, const std::span<const DebStep> steps)
{
	std::vector<std::string_view> stanzas;
	std::ranges::transform(steps, std::back_inserter(stanzas), &DebStep::stanza);
	const auto needed = needs_from_qos(stanzas);
	return needed.empty() || pkg::commands::install_dependencies(context, std::vector<std::string>{needed.begin(), needed.end()}) == DONE;
}

// Whether there is room, said with what will come
bool has_room(const std::span<const DebStep> steps)
{
	std::uint64_t download = 0;
	std::uint64_t on_disk = 0;
	for (const auto &step : steps) {
		qos::runtime::println("ubuntu:{} {}{}{}", step.name, field(step.stanza, "Version"),
			step.replaces ? " (replaces " + *step.replaces + ")" : std::string{}, step.is_automatic ? " (a dependency)" : "");
		download += number_in(step.stanza, "Size");
		on_disk += number_in(step.stanza, "Installed-Size") * 1024;
	}
	qos::runtime::println("{} package{}: {} to fetch, {} on the disk", steps.size(), steps.size() == 1 ? "" : "s",
		megabytes(download), megabytes(on_disk));
	fs::Space room{};
	if (fs::space("data", room) && on_disk > room.free * room.unit) {
		say_problem("/data has only " + megabytes(room.free * room.unit) + " left");
		return false;
	}
	return true;
}

std::expected<std::string, std::string> fetch(bindist::Client &client, const std::string_view mirror, const DebStep &step)
{
	const auto size = number_in(step.stanza, "Size");
	fs::Space room{};
	if (fs::space(layout::DOWNLOADS, room) && size > room.free * room.unit) {
		return std::unexpected(megabytes(size) + " to fetch, /tmp has room for " + megabytes(room.free * room.unit)
			+ " (pkg's memory limit)");
	}
	const std::string sum{field(step.stanza, "SHA256")};
	if (sum.empty()) {
		return std::unexpected(std::string{"its list has no SHA-256 for it"});
	}
	auto path = std::string{layout::DOWNLOADS} + "/package.deb";
	const auto got = client.download(std::string{mirror} + "/" + std::string{field(step.stanza, "Filename")}, path,
		{.size = size, .sha256 = sum});
	if (!got) {
		return std::unexpected(bindist::describe(got.error()));
	}
	return path;
}

// QOS's packages' files in Ubuntu's root added
void add_qos_files(installing::Owners &owners)
{
	const auto cache = Cache::open(Access::READ);
	if (!cache) {
		return;
	}
	std::vector<std::string> problems;	// said by QOS's own commands
	for (const auto &[name, package] : cache->installed(problems)) {
		for (const auto &file : package.files) {
			const auto place = pkg::installing::place_of(name, file);
			// as Ubuntu names it: /lib is /usr/lib there
			const auto path = place.starts_with(ROOT) ? paths::from_root(place.substr(ROOT.size())) : std::nullopt;
			if (path) {
				owners[*path] = installing::qos_owner(name);
			}
		}
	}
}

int carry_out(const Context &context, const std::span<const DebStep> steps, DpkgDatabase &database)
{
	const auto mirror = mirror_of(context.settings);
	if (mirror.empty()) {
		say_problem("Ubuntu's packages are off (ubuntu-mirror in bindist.conf)");
		return FAILED;
	}
	if (!has_qos_packages(context, steps) || !has_room(steps)) {
		return FAILED;
	}
	bindist::Client client{context.settings};
	auto owners = installing::owners_of(database);
	add_qos_files(owners);
	for (const auto &step : steps) {
		// one asked for gets links unless --no-links; an installed one keeps its choice
		const bool is_linked = !step.is_automatic
			&& (step.replaces && !database.installed().at(step.name).is_automatic ? installing::has_links(step.name, database)
											    : context.makes_links);
		const auto deb = fetch(client, mirror, step);
		const auto done = deb ? installing::install(*deb, step, is_linked, database, owners) : std::unexpected(deb.error());
		static_cast<void>(fs::remove(std::string{layout::DOWNLOADS} + "/package.deb"));
		if (!done) {
			say_problem("ubuntu:" + step.name + ": " + done.error());
			return FAILED;
		}
		say_warnings(done->warnings);
		qos::runtime::println("installed ubuntu:{} {}{}{}", step.name, field(step.stanza, "Version"),
			done->commands.empty() ? "" : ", its commands:", joined(done->commands, ""));
		if (!step.is_automatic && field(database.installed().at(step.name).stanza, "Status").ends_with("unpacked")) {
			qos::runtime::println("  its install script didn't run: a name or setting it makes may be missing");
		}
	}
	return DONE;
}

// The plan carried out, or why there is none
int carry_out_plan(const Context &context, const std::expected<std::vector<DebStep>, std::string> &plan, DpkgDatabase &database)
{
	if (!plan) {
		say_problem("ubuntu: " + plan.error());
		return FAILED;
	}
	if (plan->empty()) {
		qos::runtime::println("ubuntu: nothing to do");
		return DONE;
	}
	return carry_out(context, *plan, database);
}

void say_package(const std::string_view name, const std::string_view stanza, const DpkgDatabase &database,
	const PackageList *const list)
{
	const auto here = database.installed().find(name);
	std::string state;
	if (here != database.installed().end()) {
		const auto version = field(here->second.stanza, "Version");
		state = "  [installed " + std::string{version};
		const auto newest = list != nullptr ? field(list->find(name), "Version") : std::string_view{};
		if (!newest.empty() && compare_debian_versions(newest, version) == std::strong_ordering::greater) {
			state += ", " + std::string{newest} + " can be had";
		}
		state += "]";
	}
	qos::runtime::println("{:<27} {:<24} {}{}", "ubuntu:" + std::string{name}, field(stanza, "Version"), summary_of(stanza), state);
}

bool are_installed(const Names names, const DpkgDatabase &database)
{
	for (const auto &name : names) {
		if (!database.installed().contains(name)) {
			say_problem("ubuntu:" + name + ": not installed");
			return false;
		}
	}
	return true;
}

int remove_all(const std::span<const std::string> names, DpkgDatabase &database)
{
	auto owners = installing::owners_of(database);
	for (const auto &name : names) {
		const auto removed = installing::remove(name, database, owners);
		if (!removed) {
			say_problem("ubuntu:" + name + ": " + removed.error());
			return FAILED;
		}
		say_warnings(removed->warnings);
		qos::runtime::println("removed ubuntu:{}", name);
	}
	return DONE;
}

} // namespace pkg::ubuntu::commands::detail

namespace pkg::ubuntu::commands {

int update(const Context &context)
{
	const auto mirror = mirror_of(context.settings);
	if (mirror.empty() || context.arch != "x86_64") {
		return detail::DONE;
	}
	if (!detail::is_locked(Access::CHANGE)) {
		return detail::FAILED;
	}
	bindist::Client client{context.settings};
	return update_lists(client, mirror) ? detail::DONE : detail::FAILED;
}

int list_installed()
{
	const auto database = DpkgDatabase::read();
	if (database.installed().empty()) {
		return detail::DONE;
	}
	const auto list = read_lists();
	for (const auto &[name, package] : database.installed()) {
		detail::say_package(name, package.stanza, database, &list);
	}
	return detail::DONE;
}

int search(const std::string_view text)
{
	const auto database = DpkgDatabase::read();
	const auto list = read_lists();
	for (const auto &package : list.search(text)) {
		detail::say_package(package.name, package.stanza, database, &list);
	}
	return detail::DONE;
}

int info(const std::string_view name)
{
	const auto database = DpkgDatabase::read();
	const auto list = read_lists();
	const auto stanza = list.find(name);
	const auto here = database.installed().find(name);
	if (stanza.empty() && here == database.installed().end()) {
		detail::say_problem("ubuntu:" + std::string{name} + ": no such package (pkg update?)");
		return detail::FAILED;
	}
	if (!stanza.empty()) {
		qos::runtime::println("{}\n", detail::summary_of(stanza));
		qos::runtime::println("ubuntu:{} {}", name, field(stanza, "Version"));
		qos::runtime::println("  {} to fetch, {} on the disk", detail::megabytes(detail::number_in(stanza, "Size")),
			detail::megabytes(detail::number_in(stanza, "Installed-Size") * 1024));
		for (const auto label : {"Provides", "Pre-Depends", "Depends"}) {
			if (const auto value = field(stanza, label); !value.empty()) {
				qos::runtime::println("  {}: {}", label, value);
			}
		}
	}
	if (const auto *const ours = from_qos(name)) {
		qos::runtime::println("  not installed from Ubuntu: {}", ours->qos_package.empty() ? std::string{"only install scripts need it"}
			: "QOS's package " + std::string{ours->qos_package} + " has it");
	}
	if (here != database.installed().end()) {
		qos::runtime::println("installed: {} ({}), in /data/linux", field(here->second.stanza, "Version"),
			here->second.is_automatic ? "a dependency" : "asked for");
	}
	return detail::DONE;
}

int install(const Context &context, const Names names)
{
	if (!detail::is_locked(Access::CHANGE)) {
		return detail::FAILED;
	}
	auto database = DpkgDatabase::read();
	const auto plan = plan_install(names, read_lists(), database.installed());
	if (plan) {
		for (const auto &name : names) {	// asked for by name now: autoremove leaves it
			static_cast<void>(database.set_automatic(name, false));
		}
	}
	return detail::carry_out_plan(context, plan, database);
}

int reinstall(const Context &context, const Names names)
{
	if (!detail::is_locked(Access::CHANGE)) {
		return detail::FAILED;
	}
	auto database = DpkgDatabase::read();
	if (!detail::are_installed(names, database)) {
		return detail::FAILED;
	}
	std::vector<DebStep> steps;
	{
		const auto list = read_lists();
		for (const auto &name : names) {
			const auto &here = database.installed().at(name);
			const auto version = field(here.stanza, "Version");
			const auto stanza = list.find(name);
			if (field(stanza, "Version") != version) {
				detail::say_problem("ubuntu:" + name + ": Ubuntu has another version than " + std::string{version}
					+ " now: pkg upgrade ubuntu:" + name);
				return detail::FAILED;
			}
			steps.push_back({.name = name, .stanza = std::string{stanza}, .is_automatic = here.is_automatic,
				.replaces = std::string{version}});
		}
	}
	return detail::carry_out(context, steps, database);
}

int upgrade(const Context &context, const Names names)
{
	if (!detail::is_locked(Access::CHANGE)) {
		return detail::FAILED;
	}
	auto database = DpkgDatabase::read();
	if (database.installed().empty() && names.empty()) {
		return detail::DONE;
	}
	return detail::carry_out_plan(context, plan_upgrade(names, read_lists(), database.installed()), database);
}

int remove(const Names names)
{
	if (!detail::is_locked(Access::CHANGE)) {
		return detail::FAILED;
	}
	auto database = DpkgDatabase::read();
	if (!detail::are_installed(names, database)) {
		return detail::FAILED;
	}
	auto gone = dependents_of(names, database.installed());
	std::vector<std::string> asked_for;	// the others only came along: they go too
	std::ranges::copy_if(gone, std::back_inserter(asked_for), [&database](const std::string &name) {
		const auto package = database.installed().find(name);
		return package == database.installed().end() || !package->second.is_automatic;
	});
	if (!asked_for.empty()) {
		detail::say_problem("ubuntu: needed by" + detail::joined(asked_for, "ubuntu:"));
		return detail::FAILED;
	}
	gone.insert(gone.end(), names.begin(), names.end());
	const auto done = detail::remove_all(gone, database);
	if (const auto spare = unneeded(database.installed()); done == detail::DONE && !spare.empty()) {
		qos::runtime::println("no longer needed (pkg autoremove):{}", detail::joined(spare, "ubuntu:"));
	}
	return done;
}

int autoremove()
{
	if (!detail::is_locked(Access::CHANGE)) {
		return detail::FAILED;
	}
	auto database = DpkgDatabase::read();
	return detail::remove_all(unneeded(database.installed()), database);
}

int verify(const Names names)
{
	const auto database = DpkgDatabase::read();
	if (!detail::are_installed(names, database)) {
		return detail::FAILED;
	}
	bool is_intact = true;
	for (const auto &[name, package] : database.installed()) {
		if (!names.empty() && !std::ranges::contains(names, name)) {
			continue;
		}
		const auto problems = installing::verify(name, database);
		detail::say_warnings(problems);
		qos::runtime::println("ubuntu:{} {}: {}", name, field(package.stanza, "Version"), problems.empty() ? "intact" : "CHANGED");
		is_intact = is_intact && problems.empty();
	}
	return is_intact ? detail::DONE : detail::FAILED;
}

int files(const std::string_view name)
{
	const auto database = DpkgDatabase::read();
	if (!detail::are_installed(std::vector{std::string{name}}, database)) {
		return detail::FAILED;
	}
	for (const auto &path : database.paths_of(name)) {
		const auto place = std::string{detail::ROOT} + path;
		if (!files::is_directory(place) || layout::link_target(place)) {
			qos::runtime::println("/{}", place);
		}
	}
	return detail::DONE;
}

bool say_owner(const std::string_view path)
{
	auto wanted = qos::runtime::paths::fs_path(path);
	if (const auto target = layout::link_target(wanted); target && !wanted.starts_with(detail::ROOT)) {
		wanted = *target;	// a command's link in data/bin
	}
	if (!wanted.starts_with(detail::ROOT)) {
		return false;
	}
	const auto database = DpkgDatabase::read();
	const auto owners = installing::owners_of(database);
	const auto owner = owners.find(std::string_view{wanted}.substr(detail::ROOT.size()));
	if (owner == owners.end()) {
		return false;
	}
	qos::runtime::println("/{}: ubuntu:{} {}", wanted, owner->second, field(database.installed().at(owner->second).stanza, "Version"));
	return true;
}

std::set<std::string> needed_from_qos()
{
	const auto database = DpkgDatabase::read();
	std::vector<std::string_view> stanzas;
	for (const auto &[name, package] : database.installed()) {
		stanzas.push_back(package.stanza);
	}
	return needs_from_qos(stanzas);
}

} // namespace pkg::ubuntu::commands
