#pragma once

// pkg's commands for Ubuntu's packages (ubuntu:NAME; the names here are
// without that), each answering with the exit code, as those of
// ../commands.h. They run after QOS's own part of a command.

#include "../commands.h"

#include <set>
#include <span>
#include <string>
#include <string_view>

namespace pkg::ubuntu::commands {

using Context = pkg::commands::Context;
using Names = std::span<const std::string>;

int update(const Context &context);
int list_installed();
int search(std::string_view text);
int info(std::string_view name);
int install(const Context &context, Names names);
int reinstall(const Context &context, Names names);
int upgrade(const Context &context, Names names);	// none: every one
int remove(Names names);
int autoremove();
int verify(Names names);	// none: every one
int files(std::string_view name);
// Whether path is one of Ubuntu's packages' (then it was said whose)
bool say_owner(std::string_view path);

// QOS's packages that the installed ones need
std::set<std::string> needed_from_qos();

} // namespace pkg::ubuntu::commands
