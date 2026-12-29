// update FILE mods/NAME: install a module (Docs/Signing.md); update FILE
// QKernel: replace QKernel. The file is sent to the daemon, which installs
// it only if it is validly signed with a key of etc/trusted_keys; the
// module or QKernel is used from the next boot.
// update --daemon: the daemon, started by mods/startup with clearance 1
// (programs::CLEARANCE_MODULES), listening on the local socket "update" for
// anyone, a line on its output for each request. Exits with 0 when
// installed, 1 when refused or failed, 2 for wrong arguments.
#include "client.h"
#include "daemon.h"

#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

int main()
{
	const auto arguments = qos::runtime::arguments();
	if (arguments.size() == 1 && arguments[0] == "--daemon") {
		return update::daemon::serve();
	}
	if (arguments.size() != 2) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: update FILE mods/NAME|QKernel   (or update --daemon)");
		return 2;
	}
	return update::client::install(arguments[0], arguments[1]);
}
