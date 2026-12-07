// The module startup: the programs QKernel starts at boot, all at once, each
// on a free processor (interface qos/modules/startup.h). Ring 0 code that
// calls programs::run, an export of QKernel's module programs: each program
// on a terminal of its own (the module channels): motd 1, ls 2, typing 3,
// lua 4 (interactive, shown at the end), lspci 5.
#include "qos/modules/startup.h"
#include "qos/modules/channels.h"
#include "qos/modules/netstack.h"
#include "qos/modules/programs.h"
#include "qos/abi/module_api.h"

#include <cstdint>
#include <string_view>

using namespace std::literals;

std::uint32_t startup::run()
{
	// QEMU's user network on the first e1000 (does nothing without one)
	netstack::configure("e1000", 0, {.address = {{10, 0, 2, 15}}, .prefix_length = 24, .gateway = {{10, 0, 2, 2}}});
	// each on a terminal of its own (QKernel's lines stay on terminal 0)
	programs::run(programs::IfNoFreeCore::DONT_RUN, "bin/motd"sv, {}, {.terminal = 1});
	programs::run(programs::IfNoFreeCore::DONT_RUN, "bin/ls"sv, {}, {.terminal = 2});
	programs::run(programs::IfNoFreeCore::DONT_RUN, "bin/typing"sv, {}, {.terminal = 3});	// waits up to 30 s for a key there
	programs::run(programs::IfNoFreeCore::WAIT, "bin/lspci"sv, {}, {.terminal = 5});	// a processor once motd or ls is done
	// a processor once motd or ls is done; without bin/lua terminal 0 stays
	if (programs::run(programs::IfNoFreeCore::WAIT, "bin/lua"sv, {"-i"sv}, {.terminal = 4}) != programs::FAILED) {
		channels::show(4);
	}
	return 0;
}

namespace startup::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<startup::run>("run", qos::module_api::MODULES_ONLY),
};

} // namespace startup::detail

QOS_MODULE("startup", startup::detail::EXPORTS, nullptr);
