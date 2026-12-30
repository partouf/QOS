#pragma once

// pkg's commands (pkg.cpp reads the arguments): each answers with the
// program's exit code (0 done, 1 failed, 2 bad arguments)

#include "package_versions.h"

#include "bindist/settings.h"

#include <span>
#include <string>
#include <string_view>

namespace pkg::commands {

struct Context {
	bindist::Settings settings;
	std::string release;	// the settings' "release": which builds are this system's
	std::string arch;	// the settings' "arch"
	ProductNaming naming;	// the settings' "product-prefix" and "product-suffix"
	bool is_verbose = false;	// --verbose: also what is refused and why
	bool makes_links = true;	// false: install --no-links (no links in data/bin for new packages)
};

int update(const Context &context);
int list(const Context &context, std::string_view text);	// text empty: every package
int info(const Context &context, std::string_view name);
int install(const Context &context, std::span<const std::string> names);
// Those not installed yet, as dependencies (Ubuntu's packages need them)
int install_dependencies(const Context &context, std::span<const std::string> names);
int reinstall(const Context &context, std::span<const std::string> names);
int remove(const Context &context, std::span<const std::string> names);
int autoremove(const Context &context);
int upgrade(const Context &context, std::span<const std::string> names);
int verify(const Context &context, std::span<const std::string> names);
int files(const Context &context, std::string_view name);
int owner(const Context &context, std::string_view path);

} // namespace pkg::commands
