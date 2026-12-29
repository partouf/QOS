// grouptest probe|fault|raw DISK: what ends a program. "probe": calls the module
// probe (probe::control(0), CR0), which only daemons and the system may
// call (Export::flags' clearance limit): with clearance 2 or lower it prints CR0 and
// exits with 0; with a higher one QKernel ends it at the call (exit code
// 128 + 31, SIGSYS). "fault": reads address 0, a page fault: QKernel ends
// it (128 + 11, SIGSEGV) and its processor goes on. "raw DISK": unlocks
// disk DISK (ata::allow_writes, clearances 0-2), then reads its sector 0 and
// writes a pattern over sectors 0 and 1 through ata's raw calls (groups
// 0-1, only while QOS runs from a disk in memory): with clearance 1 on a QOS
// running from its own disk each prints NOT_FROM_MEMORY (2) and the disk
// stays as it was; with clearance 2 QKernel ends it at the first raw call (128 +
// 31). Exits with 2 for bad arguments.
#include "qos/modules/ata.h"
#include "qos/modules/probe.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <string_view>
#include <vector>

namespace grouptest::detail {

int try_raw_access(const std::string_view number)
{
	std::uint32_t value = 0;
	const auto [end, error] = std::from_chars(number.data(), number.data() + number.size(), value);
	if (error != std::errc{} || end != number.data() + number.size() || value >= ata::DISKS) {
		return 2;
	}
	const auto disk = static_cast<ata::Disk>(value);
	qos::runtime::println("grouptest: allow_writes {}", ata::allow_writes(disk));
	std::vector<char> sectors(2 * 512, 'Q');
	const auto read = ata::raw_read(disk, 0, std::span<char>{sectors.data(), 512});
	qos::runtime::println("grouptest: raw_read {}", static_cast<std::uint32_t>(read));
	std::ranges::fill(sectors, 'Q');
	const auto written = ata::raw_write(disk, 0, sectors);
	qos::runtime::println("grouptest: raw_write {}", static_cast<std::uint32_t>(written));
	const auto flushed = ata::raw_flush(disk);
	qos::runtime::println("grouptest: raw_flush {}", static_cast<std::uint32_t>(flushed));
	return 0;
}

} // namespace grouptest::detail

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
	if (arguments.size() == 2 && arguments[0] == "raw"sv) {
		return grouptest::detail::try_raw_access(arguments[1]);
	}
	qos::runtime::println(qos::runtime::stream::err(), "usage: grouptest probe|fault|raw DISK");
	return 2;
}
