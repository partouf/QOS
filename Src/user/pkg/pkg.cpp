// pkg: QOS's package manager (Docs/Packages.md), a draft. Packages come
// from BinDist (libbindist), one application per package; each version
// carries the archive, manifest.json and its signature manifest.sig, which
// is checked against etc/trusted_keys. They are installed into
// data/pkg/NAME, their commands reachable through links in data/bin (etc/links.conf),
// their libraries through etc/libpaths.
//
//   pkg [--config FILE] [--verbose] COMMAND [ARGUMENTS]
//     update               what BinDist offers for this release and arch, into the cache
//     list                 the packages known, and Ubuntu's that are installed
//     search TEXT          those with TEXT in the name, summary or description, or of that category;
//                          Ubuntu's too (list TEXT is the same)
//     info NAME            a package's versions, needs and what is installed
//     install [--no-links] NAME...
//                          with what they need; each command linked from
//                          data/bin (--no-links: not, for the packages new
//                          here: run them from data/pkg/NAME/bin)
//     install --reinstall NAME...
//                          the installed versions fetched and put in place
//                          again (files gone or changed: verify)
//     remove NAME...       refused while an installed package needs it
//     autoremove           the dependencies nothing needs any more
//     upgrade [NAME...]    to the newest versions (every package without names)
//     verify [NAME...]     the installed files against their hashes
//     files NAME           an installed package's files
//     owner PATH           which installed package a file is of
//
// A name ubuntu:NAME is a package of Ubuntu 24.04 (ubuntu/, Docs/Packages.md,
// "Ubuntu's packages"): install ubuntu:ripgrep.
//
// --verbose (-v): also the versions update refuses, and why (otherwise
// only how many). Settings: FILE, else data/etc/bindist.conf, else etc/bindist.conf
// (bindist/settings.h; pkg also needs "release" and "arch" there). Exits
// with 0 when done, 1 when it failed, 2 for bad arguments.
#include "commands.h"
#include "layout.h"
#include "ubuntu/ubuntu_commands.h"

#include "bindist/client.h"

#include "qos/modules/fs.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pkg::detail {

constexpr int FAILED = 1;
constexpr int BAD_ARGUMENTS = 2;
constexpr std::string_view UBUNTU = "ubuntu:";

int usage()
{
	qos::runtime::println(qos::runtime::stream::err(),
		"usage: pkg [--config FILE] [--verbose] update | list [TEXT] | search TEXT | info NAME | install [--no-links] NAME...\n"
		"           | install --reinstall NAME... | remove NAME... | autoremove | upgrade [NAME...] | verify [NAME...] | files NAME | owner PATH\n"
		"NAME: a QOS package, or ubuntu:NAME, one of Ubuntu's");
	return BAD_ARGUMENTS;
}

// The settings file as fs takes it (given: from the working directory, or /...)
std::string settings_path(const std::string_view given)
{
	if (!given.empty()) {
		return qos::runtime::paths::fs_path(given);
	}
	return std::string{fs::exists(layout::LOCAL_SETTINGS) ? layout::LOCAL_SETTINGS : layout::SETTINGS};
}

// A command for QOS's packages and then for Ubuntu's: each for its names,
// both when none are given; the exit code of the first that failed
template <typename Ours, typename Theirs>
int for_both(const std::vector<std::string> &our_names, const std::vector<std::string> &their_names, Ours ours, Theirs theirs)
{
	const bool is_for_all = our_names.empty() && their_names.empty();
	const auto done = is_for_all || !our_names.empty() ? ours(our_names) : 0;
	const auto done_too = is_for_all || (done == 0 && !their_names.empty()) ? theirs(their_names) : 0;
	return done != 0 ? done : done_too;
}

} // namespace pkg::detail

int main()
{
	namespace commands = pkg::commands;
	std::vector<std::string> words;
	for (const std::string_view argument : qos::runtime::arguments()) {
		words.emplace_back(argument);
	}
	std::string config;
	bool is_verbose = false;
	while (!words.empty() && words.front().starts_with('-')) {
		if (words.front() == "--config" && words.size() >= 2) {
			config = words[1];
			words.erase(words.begin(), words.begin() + 2);
		} else if (words.front() == "--verbose" || words.front() == "-v") {
			is_verbose = true;
			words.erase(words.begin());
		} else {
			return pkg::detail::usage();
		}
	}
	if (words.empty()) {
		return pkg::detail::usage();
	}
	const auto command = words.front();
	std::vector<std::string> rest{words.begin() + 1, words.end()};
	const auto has_option = [&](const std::string_view option) {
		const bool is_there = command == "install" && !rest.empty() && rest.front() == option;
		if (is_there) {
			rest.erase(rest.begin());
		}
		return is_there;
	};
	const bool makes_links = !has_option("--no-links");
	const bool reinstalls = makes_links && has_option("--reinstall");
	const auto path = pkg::detail::settings_path(config);
	auto settings = bindist::read_settings(path);
	if (!settings) {
		qos::runtime::println(qos::runtime::stream::err(), "pkg: {}", bindist::describe(settings.error()));
		return pkg::detail::FAILED;
	}
	commands::Context context{.settings = std::move(*settings), .release = {}, .arch = {}, .naming = {}, .is_verbose = is_verbose,
		.makes_links = makes_links};
	context.release = context.settings.value_of("release");
	context.arch = context.settings.value_of("arch");
	context.naming = {.prefix = std::string{context.settings.value_of("product-prefix")},
		.suffix = std::string{context.settings.value_of("product-suffix")}};
	if (context.release.empty() || context.arch.empty()) {
		qos::runtime::println(qos::runtime::stream::err(), "pkg: {}: no release or arch", path);
		return pkg::detail::FAILED;
	}
	// downloads go into this program's own memory layer (layout::DOWNLOADS)
	if (!fs::mount(pkg::layout::DOWNLOADS, fs::Layer::MEMORY) && !fs::exists(pkg::layout::DOWNLOADS)) {
		qos::runtime::println(qos::runtime::stream::err(), "pkg: /tmp can't be mounted");
		return pkg::detail::FAILED;
	}
	std::vector<std::string> ubuntus;	// the names with "ubuntu:", without it
	std::erase_if(rest, [&ubuntus](const std::string &word) {
		const bool is_ubuntus = word.starts_with(pkg::detail::UBUNTU);
		if (is_ubuntus) {
			ubuntus.push_back(word.substr(pkg::detail::UBUNTU.size()));
		}
		return is_ubuntus;
	});
	namespace ubuntu = pkg::ubuntu::commands;
	const auto count = rest.size() + ubuntus.size();
	const auto both = [&](auto ours, auto theirs) { return pkg::detail::for_both(rest, ubuntus, ours, theirs); };
	const auto ours_with = [&context](auto command) { return [&context, command](const auto &names) { return command(context, names); }; };
	if (command == "update" && count == 0) {
		return both(ours_with([](const auto &with, const auto &) { return commands::update(with); }),
			[&](const auto &) { return ubuntu::update(context); });
	}
	if ((command == "list" && rest.size() <= 1 && ubuntus.empty()) || (command == "search" && rest.size() == 1 && ubuntus.empty())) {
		const auto text = rest.empty() ? std::string_view{} : std::string_view{rest.front()};
		const auto listed = commands::list(context, text);
		return listed != 0 ? listed : text.empty() ? ubuntu::list_installed() : ubuntu::search(text);
	}
	if (command == "info" && count == 1) {
		return ubuntus.empty() ? commands::info(context, rest.front()) : ubuntu::info(ubuntus.front());
	}
	if (command == "install" && count != 0 && reinstalls) {
		return both(ours_with(commands::reinstall), [&](const auto &names) { return ubuntu::reinstall(context, names); });
	}
	if (command == "install" && count != 0 && (rest.empty() || !rest.front().starts_with('-'))) {
		return both(ours_with(commands::install), [&](const auto &names) { return ubuntu::install(context, names); });
	}
	if (command == "remove" && count != 0) {
		return both(ours_with(commands::remove), ubuntu::remove);
	}
	if (command == "autoremove" && count == 0) {
		// Ubuntu's first: QOS's may only be there for them
		const auto done = ubuntu::autoremove();
		return done != 0 ? done : commands::autoremove(context);
	}
	if (command == "upgrade") {
		return both(ours_with(commands::upgrade), [&](const auto &names) { return ubuntu::upgrade(context, names); });
	}
	if (command == "verify") {
		return both(ours_with(commands::verify), ubuntu::verify);
	}
	if (command == "files" && count == 1) {
		return ubuntus.empty() ? commands::files(context, rest.front()) : ubuntu::files(ubuntus.front());
	}
	if (command == "owner" && rest.size() == 1 && ubuntus.empty()) {
		return commands::owner(context, rest.front());
	}
	return pkg::detail::usage();
}
