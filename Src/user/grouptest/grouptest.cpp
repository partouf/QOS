// grouptest probe|fault: what ends a program. "probe": calls the module
// probe (probe::control(0), CR0), which only daemons and the system may
// call (Export::flags' group limit): in group 2 or lower it prints CR0 and
// exits with 0; in a higher group QKernel ends it at the call (exit code
// 128 + 31, SIGSYS). "fault": reads address 0, a page fault: QKernel ends
// it (128 + 11, SIGSEGV) and its processor goes on. Exits with 2 for bad
// arguments.
#include "qos/modules/probe.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <cstdint>
#include <string_view>

int main()
{
	using namespace std::literals;
	const auto arguments = qos::runtime::arguments();
	if (arguments.size() == 1 && arguments[0] == "probe"sv) {
		qos::runtime::println("grouptest: CR0 0x{:08X}", probe::control(0));
		return 0;
	}
	if (arguments.size() == 1 && arguments[0] == "fault"sv) {
		volatile const std::uint32_t *nothing = nullptr;
		const std::uint32_t value = *nothing;
		qos::runtime::println("grouptest: read 0x{:08X} at 0 (should not be here)", value);
		return 1;
	}
	qos::runtime::println(qos::runtime::stream::err(), "usage: grouptest probe|fault");
	return 2;
}
