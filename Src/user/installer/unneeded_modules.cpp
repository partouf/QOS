// Leaving modules out (see unneeded_modules.h)
#include "unneeded_modules.h"

#include "../hardware/this_machine.h"

#include "qos/modules/fs.h"
#include "qos/runtime/print.h"

#include <string>
#include <string_view>

namespace installer::unneeded_modules::detail {

constexpr std::string_view BCE_FIRMWARE = "lib/bce.fw";	// only the module bce reads it

bool remove(const std::string &path)
{
	if (fs::remove(path)) {
		return true;
	}
	qos::runtime::println("installer: {} can't be removed from the volume in memory", path);
	return false;
}

} // namespace installer::unneeded_modules::detail

bool installer::unneeded_modules::leave_out()
{
	const auto modules = hardware::modules_on_disk();
	std::string names;
	for (const auto *const module : hardware::not_needed(modules, hardware::this_machine())) {
		if (!detail::remove(std::string{hardware::MODULES_DIRECTORY} + module->name)
			|| (module->name == "bce" && fs::exists(detail::BCE_FIRMWARE) && !detail::remove(std::string{detail::BCE_FIRMWARE}))) {
			return false;
		}
		names += " " + module->name;
	}
	if (!names.empty()) {
		qos::runtime::println("installer: not installed, their device isn't in this machine:{}", names);
	}
	return true;
}
