// The module startup: the programs QKernel starts at boot, all at once, each
// on a free processor (interface qos/modules/startup.h). Ring 0 code that
// calls programs::run, an export of QKernel's module programs: each program
// on a terminal of its own (the module channels): motd 1, ls 2, typing 3,
// lua 4 (interactive, shown at the end), lspci 5, and a second lua on 6,
// which bin/nettermd serves over UDP port 2323 and telnet port 23 (the
// module netterm). Before them test/probed (Lua over TCP port 7070, for
// investigating the machine) on 7; where it takes the only processor for
// programs, the others don't run, and the first that waits for a processor
// waits for good.
#include "qos/modules/startup.h"
#include "qos/modules/channels.h"
#include "qos/modules/programs.h"
#include "qos/abi/module_api.h"

#include <cstdint>
#include <string_view>

using namespace std::literals;

std::uint32_t startup::run()
{
	// first, so it has a processor even where there is only one for programs
	// (two cores): Lua over TCP port 7070 for investigating the machine
	// (tools/probe.py); its output on terminal 7
	programs::run(programs::IfNoFreeCore::DONT_RUN, "test/probed"sv, {}, {.terminal = 7});
	// each on a terminal of its own (QKernel's lines stay on terminal 0)
	programs::run(programs::IfNoFreeCore::DONT_RUN, "bin/motd"sv, {}, {.terminal = 1});
	programs::run(programs::IfNoFreeCore::DONT_RUN, "bin/ls"sv, {}, {.terminal = 2});
	programs::run(programs::IfNoFreeCore::DONT_RUN, "bin/typing"sv, {}, {.terminal = 3});	// waits up to 30 s for a key there
	programs::run(programs::IfNoFreeCore::WAIT, "bin/lspci"sv, {}, {.terminal = 5});	// a processor once motd or ls is done
	// a processor once motd or ls is done; without bin/lua terminal 0 stays
	if (programs::run(programs::IfNoFreeCore::WAIT, "bin/lua"sv, {"-i"sv}, {.terminal = 4}) != programs::FAILED) {
		channels::show(4);
	}
	// a second Lua on terminal 6, served over UDP port 2323 (nc -u ADDRESS 2323) and telnet (telnet ADDRESS)
	programs::run(programs::IfNoFreeCore::WAIT, "bin/lua"sv, {"-i"sv}, {.terminal = 6});
	programs::run(programs::IfNoFreeCore::WAIT, "bin/nettermd"sv, {"2323"sv, "6"sv, "23"sv});
	return 0;
}

namespace startup::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<startup::run>("run", qos::module_api::MODULES_ONLY),
};

} // namespace startup::detail

QOS_MODULE("startup", startup::detail::EXPORTS, nullptr);
