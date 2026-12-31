// What this machine has (see this_machine.h)
#include <cstdint>
#include <span>

namespace usb {
[[gnu::weak]] bool device(std::uint32_t index, std::span<char> out);	// the module may not be installed
}

#include "this_machine.h"

#include "qos/modules/fs.h"
#include "qos/modules/pci.h"
#include "qos/modules/usb.h"
#include "qos/runtime/records.h"

#include <algorithm>
#include <cpuid.h>
#include <cstring>
#include <optional>
#include <string>
#include <utility>

namespace hardware::detail {

qos::hardware::Processor processor()
{
	using qos::hardware::ProcessorVendor;
	unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
	__cpuid(0, eax, ebx, ecx, edx);
	char name[12];
	std::memcpy(name, &ebx, 4);
	std::memcpy(name + 4, &edx, 4);
	std::memcpy(name + 8, &ecx, 4);
	const std::string_view vendor{name, sizeof(name)};
	__cpuid(1, eax, ebx, ecx, edx);
	const auto base = eax >> 8 & 0xF;
	const auto family = base == 0xF ? base + (eax >> 20 & 0xFF) : base;
	const auto model = (eax >> 4 & 0xF) | (base == 0xF || base == 6 ? eax >> 12 & 0xF0 : 0);
	return {vendor == "GenuineIntel" ? ProcessorVendor::INTEL : vendor == "AuthenticAMD" ? ProcessorVendor::AMD : ProcessorVendor::OTHER,
		static_cast<std::uint16_t>(family), static_cast<std::uint16_t>(model)};
}

std::optional<std::vector<std::uint8_t>> content_of(const std::string_view path, const std::uint64_t size)
{
	std::vector<std::uint8_t> bytes(size);
	for (std::uint64_t done = 0; done < size;) {
		const auto got = fs::read(path, done, {reinterpret_cast<char *>(bytes.data() + done), size - done});
		if (got == 0 || got == fs::FAILED) {
			return std::nullopt;
		}
		done += got;
	}
	return bytes;
}

} // namespace hardware::detail

namespace hardware {

Machine this_machine()
{
	Machine machine;
	pci::Device device;
	for (std::uint32_t index = 0; pci::device(index, device); ++index) {
		machine.pci.push_back(device);
	}
	if (qos::runtime::has_module("usb")) {
		machine.usb.emplace();
		usb::Device plugged;
		for (std::uint32_t index = 0; usb::device(index, plugged); ++index) {
			machine.usb->push_back(plugged);
		}
	}
	machine.processor = detail::processor();
	return machine;
}

std::vector<Module> modules_on_disk()
{
	std::vector<Module> modules;
	fs::Entry entry{};
	std::string name;
	for (std::uint32_t index = 0; fs::entry("mods", index, entry, name); ++index) {
		if (entry.type == fs::Type::DIRECTORY) {
			continue;
		}
		const auto content = detail::content_of(std::string{MODULES_DIRECTORY} + name, entry.size);
		if (auto module = content ? module_of(name, *content) : std::nullopt) {
			modules.push_back(std::move(*module));
		}
	}
	return modules;
}

std::vector<Module> all_modules()
{
	constexpr std::string_view LIST = "lib/drivers";
	auto modules = modules_on_disk();
	const auto size = fs::size(LIST);
	const auto list = size != fs::NO_SIZE ? detail::content_of(LIST, size) : std::nullopt;
	for (auto &driver : list ? drivers_of(*list) : std::vector<Module>{}) {
		if (!std::ranges::contains(modules, driver.name, &Module::name)) {
			modules.push_back(std::move(driver));
		}
	}
	return modules;
}

std::vector<Module> network_drivers()
{
	const auto slash = NETWORK_DRIVERS.find('/');
	const auto prefix = NETWORK_DRIVERS.substr(slash + 1);
	std::vector<Module> drivers;
	fs::Entry entry{};
	std::string file;
	for (std::uint32_t index = 0; fs::entry(NETWORK_DRIVERS.substr(0, slash), index, entry, file); ++index) {
		if (entry.type != fs::Type::REGULAR || !file.starts_with(prefix)) {
			continue;
		}
		const auto name = file.substr(prefix.size());
		const auto content = detail::content_of(std::string{NETWORK_DRIVERS} + name, entry.size);
		if (auto driver = content ? module_of(name, *content) : std::nullopt) {
			driver->is_installed = fs::exists(std::string{MODULES_DIRECTORY} + name);
			drivers.push_back(std::move(*driver));
		}
	}
	return drivers;
}

bool is_network_driver(const std::string_view name)
{
	return fs::exists(std::string{NETWORK_DRIVERS} + std::string{name});
}

} // namespace hardware
