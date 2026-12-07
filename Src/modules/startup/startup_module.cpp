// The module startup: the programs QKernel starts at boot, all at once, each
// on a free processor (interface qos/modules/startup.h). Ring 0 code that
// calls programs::run, an export of QKernel's module programs, and shows
// terminal 1 (the module channels) with bin/lua on it, interactive.
#include "qos/modules/startup.h"
#include "qos/modules/channels.h"
#include "qos/modules/programs.h"
#include "qos/abi/module_api.h"

#include <cstdint>
#include <string_view>

using namespace std::literals;

std::uint32_t startup::run()
{
	programs::run(programs::IfNoFreeCore::DONT_RUN, "bin/motd"sv);
	programs::run(programs::IfNoFreeCore::DONT_RUN, "bin/ls"sv);
	programs::run(programs::IfNoFreeCore::DONT_RUN, "bin/typing"sv);	// waits up to 30 s for a key
	// a processor once motd or ls is done; without bin/lua terminal 0 stays
	if (programs::run(programs::IfNoFreeCore::WAIT, "bin/lua"sv, {"-i"sv}, {.terminal = 1}) != programs::FAILED) {
		channels::show(1);
	}
	return 0;
}

namespace startup::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<startup::run>("run", qos::module_api::MODULES_ONLY),
};

} // namespace startup::detail

QOS_MODULE("startup", startup::detail::EXPORTS, nullptr);
