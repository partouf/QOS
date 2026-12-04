// The module startup: the programs QKernel runs at boot, in order (interface
// qos/modules/startup.h). Ring 0 code that only calls programs::run, an
// export of QKernel's module programs.
#include "qos/modules/startup.h"
#include "qos/modules/programs.h"
#include "qos/abi/module_api.h"

#include <cstdint>
#include <string_view>

using namespace std::literals;

std::uint32_t startup::run()
{
	programs::run("bin/motd"sv);
	programs::run("bin/ls"sv);
	programs::run("bin/typing"sv);	// waits up to 30 s for a key
	return 0;
}

namespace startup::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<startup::run>("run", qos::module_api::MODULES_ONLY),
};

} // namespace startup::detail

QOS_MODULE("startup", startup::detail::EXPORTS, nullptr, 0);
