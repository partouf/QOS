// pkg: QOS's package manager (Docs/Packages.md), a draft. Packages come
// from BinDist (libbindist), one application per package; each version
// carries the archive, manifest.json and its signature manifest.sig, which
// is checked against etc/trusted_keys. They are installed into
// data/pkg/NAME, their commands reachable through links in data/bin (etc/links.conf),
// their libraries through etc/libpaths.
//
//   pkg [--config FILE] [--verbose] COMMAND [ARGUMENTS]
//     update               what BinDist offers for this release and arch, into the cache
//     list [TEXT]          the packages known (TEXT: in the name, summary or description, or the category)
//     search TEXT          the same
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
// --verbose (-v): also the versions update refuses, and why (otherwise
// only how many). Settings: FILE, else data/etc/bindist.conf, else etc/bindist.conf
// (bindist/settings.h; pkg also needs "release" and "arch" there). Exits
// with 0 when done, 1 when it failed, 2 for bad arguments.
#include "commands.h"
#include "layout.h"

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

int usage()
{
	qos::runtime::println(qos::runtime::stream::err(),
		"usage: pkg [--config FILE] [--verbose] update | list [TEXT] | search TEXT | info NAME | install [--no-links] NAME...\n"
		"           | install --reinstall NAME... | remove NAME... | autoremove | upgrade [NAME...] | verify [NAME...] | files NAME | owner PATH");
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
	bool makes_links = true;
	if (command == "install" && !rest.empty() && rest.front() == "--no-links") {
		makes_links = false;
		rest.erase(rest.begin());
	}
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
	const auto one = [&rest](auto run) { return rest.size() == 1 ? run(rest.front()) : pkg::detail::usage(); };
	if (command == "update" && rest.empty()) {
		return commands::update(context);
	}
	if (command == "list" && rest.size() <= 1) {
		return commands::list(context, rest.empty() ? std::string_view{} : std::string_view{rest.front()});
	}
	if (command == "search") {
		return one([&](const std::string &text) { return commands::list(context, text); });
	}
	if (command == "info") {
		return one([&](const std::string &name) { return commands::info(context, name); });
	}
	if (command == "install" && rest.size() > 1 && rest.front() == "--reinstall") {
		return commands::reinstall(context, std::span{rest}.subspan(1));
	}
	if (command == "install" && !rest.empty() && !rest.front().starts_with('-')) {
		return commands::install(context, rest);
	}
	if (command == "remove" && !rest.empty()) {
		return commands::remove(context, rest);
	}
	if (command == "autoremove" && rest.empty()) {
		return commands::autoremove(context);
	}
	if (command == "upgrade") {
		return commands::upgrade(context, rest);
	}
	if (command == "verify") {
		return commands::verify(context, rest);
	}
	if (command == "files") {
		return one([&](const std::string &name) { return commands::files(context, name); });
	}
	if (command == "owner") {
		return one([&](const std::string &file) { return commands::owner(context, file); });
	}
	return pkg::detail::usage();
}
