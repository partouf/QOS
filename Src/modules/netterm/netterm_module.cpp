// The ring 0 module netterm: a terminal served over UDP and telnet
// (interface qos/modules/netterm.h; the server: server.cpp). This file
// holds the export.
#include "server.h"

#include "qos/modules/channels.h"
#include "qos/modules/netterm.h"
#include "qos/abi/module_api.h"
#include "qos/modules/programs.h"

#include <cstdint>

bool netterm::serve(const std::uint32_t port, const std::uint32_t telnet_port, const std::uint32_t terminal_number)
{
	constexpr std::uint32_t PORT_LIMIT = 0xFFFF;
	const auto terminal = static_cast<channels::Terminal>(terminal_number);
	if (port == 0 || port > PORT_LIMIT || telnet_port > PORT_LIMIT || !channels::watch(terminal)) {
		return false;
	}
	return server::run(static_cast<std::uint16_t>(port), static_cast<std::uint16_t>(telnet_port), terminal);
}

namespace netterm::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	// serving one of the machine's terminals (and what is typed into it)
	// to the network: the daemons' (sbin/nettermd at boot), not a remote
	// user's (sbin/sshd's commands, clearance 5)
	qos::module_api::export_function<netterm::serve>("serve", qos::module_api::up_to_clearance(programs::CLEARANCE_DAEMONS)),
};

} // namespace netterm::detail

QOS_MODULE("netterm", netterm::detail::EXPORTS, nullptr);
