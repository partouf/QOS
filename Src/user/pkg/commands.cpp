// pkg's commands (see commands.h)
#include "commands.h"
#include "cache.h"
#include "installing.h"
#include "layout.h"
#include "package_versions.h"
#include "running_system.h"
#include "ubuntu/ubuntu_commands.h"

#include "bindist/client.h"

#include "qos/runtime/paths.h"
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

#include <algorithm>
#include <ctime>
#include <set>

namespace pkg::commands::detail {

constexpr int DONE = 0;
constexpr int FAILED = 1;
constexpr std::string_view MANIFEST = "manifest.json";
constexpr std::string_view SIGNATURE = "manifest.sig";

void say_problem(const std::string_view text)
{
	qos::runtime::println(qos::runtime::stream::err(), "pkg: {}", text);
}

void say_problems(const std::vector<std::string> &problems)
{
	for (const auto &problem : problems) {
		say_problem(problem);
	}
}

std::expected<Cache, int> opened(const Access access)
{
	auto cache = Cache::open(access);
	if (!cache) {
		say_problem(cache.error());
		return std::unexpected(FAILED);
	}
	return std::move(*cache);
}

// The newest version of a catalogue's candidates that isn't withdrawn
const Candidate *newest(const std::vector<Candidate> &candidates)
{
	const Candidate *best = nullptr;
	for (const auto &candidate : candidates) {
		if (!candidate.is_withdrawn
			&& (best == nullptr || compare_versions(candidate.manifest.version, best->manifest.version) == std::strong_ordering::greater)) {
			best = &candidate;
		}
	}
	return best;
}

// Why a version wasn't taken: a refusal is the version's own fault (not a
// QOS package, a bad signature or manifest) and is reported, not a failure
// of the update; anything else (the network, the cache) is
struct NotTaken {
	std::string text;
	bool is_refusal;
};

NotTaken refusal(std::string text)
{
	return NotTaken{.text = std::move(text), .is_refusal = true};
}

NotTaken failure(std::string text)
{
	return NotTaken{.text = std::move(text), .is_refusal = false};
}

// A new version's manifest and signature fetched (from the BinDist
// product), checked and kept; why not otherwise
std::expected<void, NotTaken> fetch_version(bindist::Client &client, const Cache &cache, const Context &context,
	const std::string &product, const std::string &name, const std::string &version)
{
	const auto listed = client.files(product, version);
	if (!listed) {
		return std::unexpected(failure(bindist::describe(listed.error())));
	}
	std::vector<RemoteFile> remote;
	const bindist::VersionFile *manifest_file = nullptr;
	const bindist::VersionFile *signature_file = nullptr;
	for (const auto &file : *listed) {
		remote.push_back({.id = file.id, .size = file.size, .sha256 = file.sha256, .name = file.name});
		// by name, not type: a large upload loses its type
		if (file.name == MANIFEST) {
			manifest_file = &file;
		} else if (file.name == SIGNATURE) {
			signature_file = &file;
		}
	}
	if (manifest_file == nullptr || signature_file == nullptr) {
		return std::unexpected(refusal("no manifest.json or manifest.sig: not a QOS package"));
	}
	std::string texts[2];
	const bindist::VersionFile *wanted[2] = {manifest_file, signature_file};
	for (int i = 0; i < 2; ++i) {
		const auto link = client.download_link(product, version, wanted[i]->id);
		if (!link) {
			return std::unexpected(failure(wanted[i]->name + ": " + bindist::describe(link.error())));
		}
		auto text = client.fetch(*link, wanted[i]->size, {.size = wanted[i]->size, .sha256 = wanted[i]->sha256});
		if (!text) {
			return std::unexpected(failure(wanted[i]->name + ": " + bindist::describe(text.error())));
		}
		texts[i] = std::move(*text);
	}
	const auto manifest = verified_manifest(texts[0], texts[1]);
	if (!manifest) {
		return std::unexpected(refusal("refused: " + manifest.error()));
	}
	if (manifest->name != name || manifest->version != version || manifest->release != context.release
		|| manifest->arch != context.arch) {
		return std::unexpected(refusal("refused: the manifest names " + manifest->name + " " + manifest->version + " for "
			+ manifest->release + " " + manifest->arch));
	}
	if (!cache.save_version(name, version, texts[0], texts[1], remote)) {
		return std::unexpected(failure("can't be kept in the cache"));
	}
	return {};
}

// One package's versions brought up to date in the cache; false if it
// failed. Refused versions are counted in refused (and said with --verbose)
bool update_package(bindist::Client &client, const Cache &cache, const Context &context, const std::string &product,
	const std::string &name, std::size_t &refused)
{
	const auto refuse = [&](const std::string &why) {
		++refused;
		if (context.is_verbose) {
			say_problem(why);
		}
	};
	const auto versions = client.versions(product);
	if (!versions) {
		say_problem(name + ": " + bindist::describe(versions.error()));
		return false;
	}
	auto old_state = cache.state(name);
	PackageState state{.application_id = product, .refreshed = static_cast<std::int64_t>(std::time(nullptr)), .versions = {}};
	const bool takes_disabled = context.settings.channel == "Test";
	bool is_complete = true;
	for (const auto &version : *versions) {
		const auto *const package_version = &version.version;
		if (!is_package_version(*package_version)) {
			refuse(name + " " + *package_version + ": not a version MAJOR.MINOR.PATCH, left out");
			continue;
		}
		const bool is_withdrawn = !version.is_active || (!version.is_enabled && !takes_disabled);
		const bool is_known = old_state && std::ranges::any_of(old_state->versions,
			[&](const VersionEntry &entry) { return entry.version == *package_version; });
		if (!is_known && is_withdrawn) {
			continue;	// never seen offered: nothing to keep
		}
		if (!is_known) {
			if (const auto fetched = fetch_version(client, cache, context, product, name, *package_version); !fetched) {
				if (fetched.error().is_refusal) {
					refuse(name + " " + *package_version + ": " + fetched.error().text);
				} else {
					say_problem(name + " " + *package_version + ": " + fetched.error().text);
					is_complete = false;
				}
				continue;
			}
			qos::runtime::println("{} {}: new", name, *package_version);
		}
		state.versions.push_back({.version = *package_version, .is_withdrawn = is_withdrawn});
	}
	if (old_state) {
		for (auto &entry : old_state->versions) {
			const bool listed = std::ranges::any_of(state.versions, [&](const VersionEntry &kept) { return kept.version == entry.version; });
			if (!listed) {
				if (!entry.is_withdrawn) {
					qos::runtime::println("{} {}: withdrawn", name, entry.version);
				}
				entry.is_withdrawn = true;
				state.versions.push_back(entry);
			}
		}
	}
	if (!cache.save_state(name, state)) {
		say_problem(name + ": its state can't be written");
		return false;
	}
	return is_complete;
}

// The plan carried out a step at a time (dependencies first): fetched
// into /tmp, installed, the archive gone again
int carry_out(const Context &context, const Cache &cache, const Plan &plan, InstalledSet &installed)
{
	if (plan.steps.empty()) {
		qos::runtime::println("nothing to do");
		return DONE;
	}
	for (const auto &step : plan.steps) {
		qos::runtime::println("{} {}{}{}", step.manifest.name, step.manifest.version,
			step.replaces ? " (replaces " + *step.replaces + ")" : std::string{},
			step.reason == Reason::DEPENDENCY ? " (a dependency)" : "");
	}
	bindist::Client client{context.settings};
	bool needs_restart = false;
	for (const auto &step : plan.steps) {
		const auto archive = installing::fetch_archive(client, cache, step);
		if (!archive) {
			say_problem(archive.error());
			return FAILED;
		}
		std::vector<std::string> warnings;
		// a package installed already keeps its choice; a new one gets links unless --no-links
		const auto old = installed.find(step.manifest.name);
		const bool is_linked = old != installed.end() ? old->second.is_linked : context.makes_links;
		auto record = installing::install(cache, step, *archive, installed,
			{.is_linked = is_linked, .is_verbose = context.is_verbose}, warnings);
		say_problems(warnings);
		if (!record) {
			say_problem(record.error());
			return FAILED;
		}
		const bool has_own_files = std::ranges::any_of(record->files, [](const PackageFile &file) { return !file.is_system; });
		qos::runtime::println("installed {} {}{}", record->name, record->version,
			has_own_files ? " in /" + layout::package_directory(record->name) : std::string{});
		needs_restart = needs_restart || std::ranges::any_of(record->files,
			[](const PackageFile &file) { return file.is_system && is_for_next_boot(file.path); });
		installed[record->name] = std::move(*record);
	}
	if (needs_restart) {
		qos::runtime::println("restart to use the new QKernel and modules: sudo reboot");
	}
	return DONE;
}

Catalogue catalogue_of(const Context &context, const Cache &cache)
{
	std::vector<std::string> problems;
	auto catalogue = cache.catalogue(context.release, context.arch, problems);
	say_problems(problems);
	return catalogue;
}

InstalledSet installed_of(const Cache &cache)
{
	std::vector<std::string> problems;
	auto installed = cache.installed(problems);
	say_problems(problems);
	return installed;
}

// What neither QOS's packages nor Ubuntu's need any more
std::vector<std::string> unneeded_by_all(const InstalledSet &installed, const SystemView &system)
{
	auto spare = unneeded(installed, system);
	const auto needed = ubuntu::commands::needed_from_qos();
	std::erase_if(spare, [&needed](const std::string &name) { return needed.contains(name); });
	return spare;
}

std::string joined(const std::vector<std::string> &names)
{
	std::string text;
	for (const auto &name : names) {
		text += " " + name;
	}
	return text;
}

} // namespace pkg::commands::detail

namespace pkg::commands {

int update(const Context &context)
{
	const auto cache = detail::opened(Access::CHANGE);
	if (!cache) {
		return cache.error();
	}
	bindist::Client client{context.settings};
	const auto applications = client.applications({.tags = {context.release, context.arch}, .search = {}});
	if (!applications) {
		detail::say_problem("the package list: " + bindist::describe(applications.error()));
		return detail::FAILED;
	}
	bool is_complete = true;
	std::size_t refused = 0;
	std::set<std::string> listed;
	for (const auto &application : *applications) {
		const auto name = context.naming.package_of(application.id);
		if (!name) {
			continue;	// another arch's product in the same account
		}
		if (!is_package_name(*name)) {
			detail::say_problem(application.id + ": not a package name, left out");
			continue;
		}
		listed.insert(*name);
		is_complete = detail::update_package(client, *cache, context, application.id, *name, refused) && is_complete;
	}
	for (const auto &name : cache->package_names()) {
		auto state = cache->state(name);
		if (listed.contains(name) || !state) {
			continue;
		}
		// said once, when it goes: its versions stay in the cache as withdrawn
		if (std::ranges::all_of(state->versions, &VersionEntry::is_withdrawn)) {
			continue;
		}
		for (auto &entry : state->versions) {
			entry.is_withdrawn = true;
		}
		static_cast<void>(cache->save_state(name, *state));
		qos::runtime::println("{}: no longer offered", name);
	}
	qos::runtime::println("{} packages for {} {}", listed.size(), context.release, context.arch);
	if (refused != 0 && !context.is_verbose) {
		qos::runtime::println("{} version{} refused (pkg --verbose update: why)", refused, refused == 1 ? "" : "s");
	}
	return is_complete ? detail::DONE : detail::FAILED;
}

int list(const Context &context, const std::string_view text)
{
	const auto cache = detail::opened(Access::READ);
	if (!cache) {
		return cache.error();
	}
	const auto catalogue = detail::catalogue_of(context, *cache);
	const auto installed = detail::installed_of(*cache);
	std::set<std::string> names;
	for (const auto &[name, candidates] : catalogue) {
		names.insert(name);
	}
	for (const auto &[name, package] : installed) {
		names.insert(name);
	}
	for (const auto &name : names) {
		const auto known = catalogue.find(name);
		const auto *best = known != catalogue.end() ? detail::newest(known->second) : nullptr;
		const auto summary = best != nullptr ? best->manifest.summary : std::string{};
		const auto is_match = [&](const std::string_view in) { return in.find(text) != std::string_view::npos; };
		if (!text.empty() && !is_match(name) && !is_match(summary)
			&& (best == nullptr || (!is_match(best->manifest.description) && best->manifest.category != text))) {
			continue;
		}
		const auto here = installed.find(name);
		std::string state;
		if (here != installed.end()) {
			state = "  [installed " + here->second.version;
			if (best != nullptr && compare_versions(best->manifest.version, here->second.version) == std::strong_ordering::greater) {
				state += ", " + best->manifest.version + " can be had";
			}
			state += "]";
		}
		qos::runtime::println("{:<20} {:<12} {}{}", name, best != nullptr ? best->manifest.version : "-", summary, state);
	}
	return detail::DONE;
}

int info(const Context &context, const std::string_view name)
{
	const auto cache = detail::opened(Access::READ);
	if (!cache) {
		return cache.error();
	}
	const auto catalogue = detail::catalogue_of(context, *cache);
	const auto installed = detail::installed_of(*cache);
	const auto known = catalogue.find(name);
	const auto here = installed.find(name);
	if (known == catalogue.end() && here == installed.end()) {
		detail::say_problem(std::string{name} + ": no such package (pkg update?)");
		return detail::FAILED;
	}
	if (known != catalogue.end()) {
		// The newest version's description and category, once
		if (const auto *best = detail::newest(known->second); best != nullptr) {
			if (!best->manifest.category.empty()) {
				qos::runtime::println("category {}", best->manifest.category);
			}
			if (!best->manifest.description.empty()) {
				qos::runtime::println("{}\n", best->manifest.description);
			}
		}
		for (const auto &candidate : known->second) {
			const auto &manifest = candidate.manifest;
			qos::runtime::println("{} {}{}: {}", manifest.name, manifest.version, candidate.is_withdrawn ? " (withdrawn)" : "",
				manifest.summary);
			if (!manifest.upstream.empty()) {
				qos::runtime::println("  upstream {}, revision {}", manifest.upstream, manifest.revision);
			}
			qos::runtime::println("  archive {} ({} bytes), {} files", manifest.archive.name, manifest.archive.size,
				manifest.files.size());
			for (const auto &need : manifest.provides) {
				qos::runtime::println("  provides {}", to_text(need, true));
			}
			for (const auto &need : manifest.needs) {
				qos::runtime::println("  needs {}", to_text(need));
			}
			for (const auto &command : manifest.commands) {
				qos::runtime::println("  command {}", installing::command_name(command));
			}
		}
	}
	if (here != installed.end()) {
		qos::runtime::println("installed: {} ({}), in /{}", here->second.version,
			here->second.reason == Reason::EXPLICIT ? "asked for" : "a dependency", layout::package_directory(name));
	}
	return detail::DONE;
}

int install(const Context &context, const std::span<const std::string> names)
{
	const auto cache = detail::opened(Access::CHANGE);
	if (!cache) {
		return cache.error();
	}
	const auto catalogue = detail::catalogue_of(context, *cache);
	auto installed = detail::installed_of(*cache);
	for (const auto &name : names) {
		auto here = installed.find(name);
		if (here != installed.end() && here->second.reason == Reason::DEPENDENCY) {
			here->second.reason = Reason::EXPLICIT;	// asked for by name now: autoremove leaves it
			static_cast<void>(cache->save_installed(here->second));
		}
	}
	const RunningSystem system;
	const auto plan = plan_install(names, catalogue, installed, system);
	if (!plan) {
		detail::say_problem(plan.error());
		return detail::FAILED;
	}
	return detail::carry_out(context, *cache, *plan, installed);
}

int install_dependencies(const Context &context, const std::span<const std::string> names)
{
	const auto cache = detail::opened(Access::CHANGE);
	if (!cache) {
		return cache.error();
	}
	auto installed = detail::installed_of(*cache);
	std::vector<std::string> missing;
	std::ranges::copy_if(names, std::back_inserter(missing), [&](const std::string &name) { return !installed.contains(name); });
	if (missing.empty()) {
		return detail::DONE;
	}
	const RunningSystem system;
	auto plan = plan_install(missing, detail::catalogue_of(context, *cache), installed, system);
	if (!plan) {
		detail::say_problem(plan.error());
		return detail::FAILED;
	}
	for (auto &step : plan->steps) {
		if (!step.replaces) {
			step.reason = Reason::DEPENDENCY;
		}
	}
	return detail::carry_out(context, *cache, *plan, installed);
}

int reinstall(const Context &context, const std::span<const std::string> names)
{
	const auto cache = detail::opened(Access::CHANGE);
	if (!cache) {
		return cache.error();
	}
	auto installed = detail::installed_of(*cache);
	const auto plan = plan_reinstall(names, detail::catalogue_of(context, *cache), installed);
	if (!plan) {
		detail::say_problem(plan.error());
		return detail::FAILED;
	}
	return detail::carry_out(context, *cache, *plan, installed);
}

int upgrade(const Context &context, const std::span<const std::string> names)
{
	const auto cache = detail::opened(Access::CHANGE);
	if (!cache) {
		return cache.error();
	}
	const auto catalogue = detail::catalogue_of(context, *cache);
	auto installed = detail::installed_of(*cache);
	const RunningSystem system;
	const auto plan = plan_upgrade(names, catalogue, installed, system);
	if (!plan) {
		detail::say_problem(plan.error());
		return detail::FAILED;
	}
	return detail::carry_out(context, *cache, *plan, installed);
}

int remove(const Context &, const std::span<const std::string> names)
{
	const auto cache = detail::opened(Access::CHANGE);
	if (!cache) {
		return cache.error();
	}
	auto installed = detail::installed_of(*cache);
	const RunningSystem system;
	InstalledSet remaining = installed;
	for (const auto &name : names) {
		if (!installed.contains(name)) {
			detail::say_problem(name + ": not installed");
			return detail::FAILED;
		}
		if (!installing::is_removable(installed.at(name))) {
			detail::say_problem(name + ": " + installing::why_not_removable(installed.at(name)));
			return detail::FAILED;
		}
		if (ubuntu::commands::needed_from_qos().contains(name)) {
			detail::say_problem(name + ": needed by Ubuntu's packages (pkg list)");
			return detail::FAILED;
		}
	}
	for (const auto &name : names) {
		auto without_others = remaining;
		for (const auto &other : names) {
			if (other != name) {
				without_others.erase(other);
			}
		}
		if (const auto dependents = dependents_of(name, without_others, system); !dependents.empty()) {
			detail::say_problem(name + ": needed by" + detail::joined(dependents));
			return detail::FAILED;
		}
	}
	for (const auto &name : names) {
		if (const auto removed = installing::remove(*cache, installed.at(name)); !removed) {
			detail::say_problem(name + ": " + removed.error());
			return detail::FAILED;
		}
		remaining.erase(name);
		qos::runtime::println("removed {}", name);
	}
	if (const auto spare = detail::unneeded_by_all(remaining, system); !spare.empty()) {
		qos::runtime::println("no longer needed (pkg autoremove):{}", detail::joined(spare));
	}
	return detail::DONE;
}

int autoremove(const Context &)
{
	const auto cache = detail::opened(Access::CHANGE);
	if (!cache) {
		return cache.error();
	}
	const auto installed = detail::installed_of(*cache);
	const RunningSystem system;
	const auto spare = detail::unneeded_by_all(installed, system);
	if (spare.empty()) {
		qos::runtime::println("nothing to remove");
	}
	for (const auto &name : spare) {
		if (!installing::is_removable(installed.at(name))) {
			qos::runtime::println("kept {}: {}", name, installing::why_not_removable(installed.at(name)));
			continue;
		}
		if (const auto removed = installing::remove(*cache, installed.at(name)); !removed) {
			detail::say_problem(name + ": " + removed.error());
			return detail::FAILED;
		}
		qos::runtime::println("removed {}", name);
	}
	return detail::DONE;
}

int verify(const Context &, const std::span<const std::string> names)
{
	const auto cache = detail::opened(Access::READ);
	if (!cache) {
		return cache.error();
	}
	std::vector<std::string> problems;
	const auto installed = cache->installed(problems);
	detail::say_problems(problems);
	bool is_intact = problems.empty();
	for (const auto &[name, package] : installed) {
		if (!names.empty() && std::ranges::find(names, name) == names.end()) {
			continue;
		}
		const auto found = installing::verify(package);
		detail::say_problems(found);
		qos::runtime::println("{} {}: {}", name, package.version, found.empty() ? "intact" : "CHANGED");
		is_intact = is_intact && found.empty();
	}
	for (const auto &name : names) {
		if (!installed.contains(name)) {
			detail::say_problem(name + ": not installed");
			is_intact = false;
		}
	}
	return is_intact ? detail::DONE : detail::FAILED;
}

int files(const Context &, const std::string_view name)
{
	const auto cache = detail::opened(Access::READ);
	if (!cache) {
		return cache.error();
	}
	const auto installed = detail::installed_of(*cache);
	const auto here = installed.find(name);
	if (here == installed.end()) {
		detail::say_problem(std::string{name} + ": not installed");
		return detail::FAILED;
	}
	for (const auto &file : here->second.files) {
		qos::runtime::println("/{}{}", installing::place_of(name, file), file.is_system ? " (system)" : "");
	}
	for (const auto &command : here->second.commands) {
		qos::runtime::println("/{}/{} (launcher)", layout::COMMANDS, installing::command_name(command));
	}
	return detail::DONE;
}

int owner(const Context &, const std::string_view path)
{
	const auto cache = detail::opened(Access::READ);
	if (!cache) {
		return cache.error();
	}
	const auto installed = detail::installed_of(*cache);
	const auto wanted = qos::runtime::paths::fs_path(path);
	for (const auto &[name, package] : installed) {
		const bool owns_file = std::ranges::any_of(package.files,
			[&](const PackageFile &file) { return installing::place_of(name, file) == wanted; });
		const bool owns_launcher = std::ranges::any_of(package.commands, [&](const std::string &command) {
			return std::string{layout::COMMANDS} + "/" + installing::command_name(command) == wanted;
		});
		if (owns_file || owns_launcher) {
			qos::runtime::println("/{}: {} {}", wanted, name, package.version);
			return detail::DONE;
		}
	}
	if (ubuntu::commands::say_owner(path)) {
		return detail::DONE;
	}
	detail::say_problem("/" + wanted + ": no installed package's");
	return detail::FAILED;
}

} // namespace pkg::commands
