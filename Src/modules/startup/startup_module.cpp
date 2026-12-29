// The module startup: the programs QKernel starts at boot, all at once, each
// on a free processor, after the screen is set up (display.cpp:
// etc/display.conf) (interface qos/modules/startup.h). Ring 0 code that
// calls programs::run, an export of QKernel's module programs: each program
// on a terminal of its own (the module channels). The first AP is shared
// (SHARED_AP, Docs/Cooperative.md): the programs that allow sharing go
// there, and the programs sh starts run only there (Sharing::ONLY); the
// others take a core of their own, so on a machine with one AP (two cores)
// they don't run.
#include "display.h"

#include "qos/modules/startup.h"
#include "qos/modules/channels.h"
#include "qos/modules/cpus.h"
#include "qos/modules/fs.h"
#include "qos/modules/programs.h"
#include "qos/modules/userenv.h"
#include "qos/abi/module_api.h"

#include <algorithm>
#include <cstdint>
#include <string_view>

using namespace std::literals;

namespace startup::detail {

// The AP shared by the programs that allow sharing (Docs/Cooperative.md)
constexpr std::uint32_t SHARED_AP = 1;

// sbin/sshd's clearance, and so its commands': one below the users' (the
// programs started here and the system's files in bin, lib and etc, clearance
// 4), so a client may read and run those but not change them
constexpr std::uint32_t SSHD_CLEARANCE = programs::CLEARANCE_USERS + 1;

// A machine's survey (tools/make_survey_disk.sh): the script sbin/survey,
// on terminal 0 (the screen, and COM1), shown. Only one of clearance 2 or
// lower, run with its file's clearance: 2 as a daemon (dmesg), 1 on the install
// CD (sbin/installer, whose raw disk calls are for clearance 1), never 0 (a
// file of clearance 0 runs in 1). Nobody of less privilege can have put it
// there.
void run_survey()
{
	fs::Entry entry{};
	if (!fs::status("sbin/survey"sv, entry) || entry.type != fs::Type::REGULAR || entry.clearance > programs::CLEARANCE_DAEMONS) {
		return;
	}
	const auto clearance = std::max<std::uint32_t>(entry.clearance, programs::CLEARANCE_MODULES);
	if (programs::run(programs::IfNoFreeCore::WAIT, "bin/sh"sv, {"sbin/survey"sv}, {.terminal = 0,
		.sharing = programs::Sharing::ALLOWED, .clearance = clearance}) != programs::FAILED) {
		static_cast<void>(channels::show(static_cast<channels::Terminal>(0)));
	}
}

// HOME on the data partition (the user's choice, 2026-12-24): data/home,
// made if missing, for every environment group made from now on; without a
// data partition it stays "/"
void set_home()
{
	constexpr auto HOME_DIRECTORY = "data/home"sv;
	fs::Entry entry{};
	if (!fs::status("data"sv, entry) || entry.type != fs::Type::DIRECTORY) {
		return;
	}
	if (!(fs::status(HOME_DIRECTORY, entry) && entry.type == fs::Type::DIRECTORY) && !fs::make_directory(HOME_DIRECTORY)) {
		return;
	}
	static_cast<void>(userenv::set_initial_var("HOME"sv, "/data/home"sv));
}

} // namespace startup::detail

std::uint32_t startup::run()
{
	display::set_up();
	detail::set_home();	// before any program has a group
	if (cpus::count() > detail::SHARED_AP) {
		static_cast<void>(cpus::share(detail::SHARED_AP));	// if not: the shell can't start programs
	}
	// first, so it has a processor even where there is only one for programs
	// (two cores): Lua over TCP port 7070 for investigating the machine
	// (tools/probe.py); its output on terminal 7
	programs::run(programs::IfNoFreeCore::DONT_RUN, "sbin/probed"sv, {},
		{.sharing = programs::Sharing::ALLOWED, .clearance = programs::CLEARANCE_DAEMONS});
	// the programs and where they run (FTXUI; the ports libstdcxx and ftxui),
	// redrawn in place every 2 s on the last terminal (Alt+F8); early, so it
	// has a processor at once
	programs::run(programs::IfNoFreeCore::WAIT, "bin/ftasklist"sv, {}, {.terminal = 7, .sharing = programs::Sharing::ALLOWED});
	// each on a terminal of its own (QKernel's lines stay on terminal 0)
	programs::run(programs::IfNoFreeCore::DONT_RUN, "bin/motd"sv, {}, {.terminal = 1});
	programs::run(programs::IfNoFreeCore::DONT_RUN, "bin/ls"sv, {"-lR"sv, "/"sv}, {.terminal = 2});	// the whole disk
	programs::run(programs::IfNoFreeCore::WAIT, "bin/lspci"sv, {}, {.terminal = 5});	// a processor once motd or ls is done
	// the shell, shown (Lua: the package lua, from it); a
	// processor once motd or ls is done; without bin/sh terminal 0 stays
	if (programs::run(programs::IfNoFreeCore::WAIT, "bin/sh"sv, {}, {.terminal = 4, .sharing = programs::Sharing::ALLOWED}) != programs::FAILED) {
		static_cast<void>(channels::show(static_cast<channels::Terminal>(4)));
	}
	// the Wayland server (Docs/Wayland.md), its desktop on terminal 3
	// (Alt+F4); clients find it through XDG_RUNTIME_DIR and WAYLAND_DISPLAY
	// (userenv). Without a picture to draw in (VGA text) it ends at once.
	programs::run(programs::IfNoFreeCore::WAIT, "sbin/wayland"sv, {}, {.terminal = 3, .sharing = programs::Sharing::ALLOWED});
	// the G19's LCD and keys (Docs/G19Daemon.md): a film it plays shows on
	// its terminal, 6 (Alt+F7); without a G19 it ends at once. Terminal 6 is
	// served over UDP port 2323 (nc -u ADDRESS 2323) and telnet (telnet ADDRESS)
	programs::run(programs::IfNoFreeCore::WAIT, "sbin/g19d"sv, {}, {.terminal = 6, .sharing = programs::Sharing::ALLOWED,
		.clearance = programs::CLEARANCE_DAEMONS});
	programs::run(programs::IfNoFreeCore::WAIT, "sbin/nettermd"sv, {"2323"sv, "6"sv, "23"sv},
		{.sharing = programs::Sharing::ALLOWED, .clearance = programs::CLEARANCE_DAEMONS});
	// SSH on port 22 (ssh ADDRESS COMMAND), in SSHD_CLEARANCE: its lines on terminal 0
	programs::run(programs::IfNoFreeCore::WAIT, "sbin/sshd"sv, {}, {.sharing = programs::Sharing::ALLOWED,
		.clearance = detail::SSHD_CLEARANCE});
	// sudo's daemon (Docs/Sudo.md): runs commands with a clearance of more
	// privilege for the holders of the keys in etc/sudo_allow; its lines on
	// terminal 0
	programs::run(programs::IfNoFreeCore::WAIT, "sbin/sudod"sv, {}, {.sharing = programs::Sharing::ALLOWED,
		.clearance = programs::CLEARANCE_DAEMONS});
	// the updater (Docs/Signing.md): installs validly signed modules for
	// anyone, with the modules' clearance; its lines on terminal 0
	programs::run(programs::IfNoFreeCore::WAIT, "sbin/update"sv, {"--daemon"sv}, {.sharing = programs::Sharing::ALLOWED,
		.clearance = programs::CLEARANCE_MODULES});
	detail::run_survey();
	return 0;
}

namespace startup::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<startup::run>("run", qos::module_api::MODULES_ONLY),
};

} // namespace startup::detail

QOS_MODULE("startup", startup::detail::EXPORTS, nullptr);
