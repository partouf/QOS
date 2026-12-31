// netmod: the network drivers, all of them on the disk (lib/net-NAME), and
// which are enabled: in mods/ too, so loaded at boot. Without a driver a
// machine has no network to fetch one, so these aren't packages
// (Docs/HardwareSupport.md).
// "netmod enable NAME", "netmod disable NAME" (sudo): through sbin/update's
// daemon, from the next boot. Exits with 0, 1 if it failed, 2 for wrong
// arguments.
#include "../hardware/matching.h"
#include "../hardware/this_machine.h"
#include "../update/client.h"

#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/records.h"
#include "qos/runtime/stream.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

using namespace std::literals;

namespace netmod::detail {

std::string_view state_of(const hardware::Module &driver)
{
	const bool is_loaded = qos::runtime::has_module(driver.name);
	if (driver.is_installed) {
		return is_loaded ? "enabled"sv : "enabled from the next boot"sv;
	}
	return is_loaded ? "disabled from the next boot"sv : "disabled"sv;
}

void print_drivers(const std::vector<hardware::Module> &drivers, const hardware::Machine &machine)
{
	for (const auto &driver : drivers) {
		std::string cards;
		for (const auto &device : machine.pci) {
			for (const auto &line : driver.lines) {
				if (!line.is_refused && qos::hardware::is_pci_device(line, device)) {
					cards += (cards.empty() ? "" : ", ") + std::string{line.label.text};
					break;
				}
			}
		}
		qos::runtime::println("{:<10} {:<28} {}", driver.name, state_of(driver), cards.empty() ? "no card here"s : "for " + cards);
	}
}

} // namespace netmod::detail

int main()
{
	const auto arguments = qos::runtime::arguments();
	const bool is_enabling = arguments.size() == 2 && arguments[0] == "enable"sv;
	const bool is_disabling = arguments.size() == 2 && arguments[0] == "disable"sv;
	auto &err = qos::runtime::stream::err();
	if (!arguments.empty() && !is_enabling && !is_disabling) {
		qos::runtime::println(err, "usage: netmod [enable NAME | disable NAME]");
		return 2;
	}
	const auto drivers = hardware::network_drivers();
	const auto machine = hardware::this_machine();
	if (arguments.empty()) {
		netmod::detail::print_drivers(drivers, machine);
		return 0;
	}
	const std::string name{arguments[1]};
	const auto driver = std::ranges::find(drivers, name, &hardware::Module::name);
	if (driver == drivers.end()) {
		qos::runtime::println(err, "netmod: no network driver {} (netmod lists them)", name);
		return 1;
	}
	const auto module = std::string{hardware::MODULES_DIRECTORY} + name;
	const auto result = is_enabling ? update::client::install("/" + std::string{hardware::NETWORK_DRIVERS} + name, module)
		: update::client::remove(module);
	if (result != 0) {
		return result;
	}
	if (is_disabling && hardware::need_of(*driver, machine) == hardware::Need::HERE) {
		qos::runtime::println("a network card here needs {}: without it that card doesn't work after the restart", name);
	}
	qos::runtime::println("restart to use it that way: sudo reboot");
	return 0;
}
