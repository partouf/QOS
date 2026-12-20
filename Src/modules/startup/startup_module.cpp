// The module startup: the programs QKernel starts at boot, all at once, each
// on a free processor, after the screen is set up (display.cpp:
// etc/display.conf) (interface qos/modules/startup.h). Ring 0 code that
// calls programs::run, an export of QKernel's module programs: each program
// on a terminal of its own (the module channels): motd 1, ls 2,
// sh 4 (the shell, shown at the end), lspci 5, and lua on 6,
// which sbin/nettermd serves over UDP port 2323 and telnet port 23 (the
// module netterm), and bin/ftasklist on 7 (the last: Alt+F8; bin/tasklist,
// the plain one, isn't started), and sbin/sshd (SSH on port 22, in group
// 5, one below the users': SSHD_GROUP; its lines on terminal 0). Before them sbin/probed (Lua over TCP port
// 7070, for investigating the machine) and bin/ftasklist, so both have a
// processor at once. The first AP is shared (SHARED_AP, Docs/Cooperative.md):
// probed, ftasklist, sh, lua, nettermd and sshd allow sharing and go there, and
// the programs sh starts run only there (Sharing::ONLY); the others take
// a core of their own, so on a machine with one AP (two cores, the E-350)
// they don't run.
#include "display.h"

#include "qos/modules/startup.h"
#include "qos/modules/channels.h"
#include "qos/modules/cpus.h"
#include "qos/modules/programs.h"
#include "qos/abi/module_api.h"

#include <cstdint>
#include <string_view>

using namespace std::literals;

namespace startup::detail {

// The AP shared by the programs that allow sharing (Docs/Cooperative.md)
constexpr std::uint32_t SHARED_AP = 1;

// sbin/sshd's group, and so its commands': one below the users' (the
// programs started here and the system's files in bin, lib and etc, group
// 4), so a client may read and run those but not change them
constexpr std::uint32_t SSHD_GROUP = programs::GROUP_USERS + 1;

} // namespace startup::detail

std::uint32_t startup::run()
{
	display::set_up();
	if (cpus::count() > detail::SHARED_AP) {
		static_cast<void>(cpus::share(detail::SHARED_AP));	// if not: the shell can't start programs
	}
	// first, so it has a processor even where there is only one for programs
	// (two cores): Lua over TCP port 7070 for investigating the machine
	// (tools/probe.py); its output on terminal 7
	programs::run(programs::IfNoFreeCore::DONT_RUN, "sbin/probed"sv, {},
		{.sharing = programs::Sharing::ALLOWED, .group = programs::GROUP_DAEMONS});
	// the programs and where they run (FTXUI; the ports libstdcxx and ftxui),
	// redrawn in place every 2 s on the last terminal (Alt+F8); early, so it
	// has a processor at once
	programs::run(programs::IfNoFreeCore::WAIT, "bin/ftasklist"sv, {}, {.terminal = 7, .sharing = programs::Sharing::ALLOWED});
	// each on a terminal of its own (QKernel's lines stay on terminal 0)
	programs::run(programs::IfNoFreeCore::DONT_RUN, "bin/motd"sv, {}, {.terminal = 1});
	programs::run(programs::IfNoFreeCore::DONT_RUN, "bin/ls"sv, {"-lR"sv, "/"sv}, {.terminal = 2});	// the whole disk
	programs::run(programs::IfNoFreeCore::WAIT, "bin/lspci"sv, {}, {.terminal = 5});	// a processor once motd or ls is done
	// the shell, shown (Lua is bin/lua from it, and on terminal 6); a
	// processor once motd or ls is done; without bin/sh terminal 0 stays
	if (programs::run(programs::IfNoFreeCore::WAIT, "bin/sh"sv, {}, {.terminal = 4, .sharing = programs::Sharing::ALLOWED}) != programs::FAILED) {
		static_cast<void>(channels::show(static_cast<channels::Terminal>(4)));
	}
	// the Wayland server (Docs/Wayland.md), its desktop on terminal 3
	// (Alt+F4); clients find it through XDG_RUNTIME_DIR and WAYLAND_DISPLAY
	// (userenv). Without a picture to draw in (VGA text) it ends at once.
	programs::run(programs::IfNoFreeCore::WAIT, "sbin/wayland"sv, {}, {.terminal = 3, .sharing = programs::Sharing::ALLOWED});
	// Lua on terminal 6, served over UDP port 2323 (nc -u ADDRESS 2323) and telnet (telnet ADDRESS)
	programs::run(programs::IfNoFreeCore::WAIT, "bin/lua"sv, {"-i"sv}, {.terminal = 6, .sharing = programs::Sharing::ALLOWED});
	programs::run(programs::IfNoFreeCore::WAIT, "sbin/nettermd"sv, {"2323"sv, "6"sv, "23"sv},
		{.sharing = programs::Sharing::ALLOWED, .group = programs::GROUP_DAEMONS});
	// SSH on port 22 (ssh ADDRESS COMMAND), in SSHD_GROUP: its lines on terminal 0
	programs::run(programs::IfNoFreeCore::WAIT, "sbin/sshd"sv, {}, {.sharing = programs::Sharing::ALLOWED,
		.group = detail::SSHD_GROUP});
	return 0;
}

namespace startup::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<startup::run>("run", qos::module_api::MODULES_ONLY),
};

} // namespace startup::detail

QOS_MODULE("startup", startup::detail::EXPORTS, nullptr);
