// The ring 0 module pci: the machine's PCI devices (interface:
// qos/modules/pci.h). Its init() looks at every bus, slot and function
// once (devices.cpp) and keeps what it finds; configuration space is read
// and written through config.cpp. This file holds the exports.
#include "config.h"
#include "devices.h"
#include "msi.h"

#include "qos/memory.h"
#include "qos/modules/pci.h"
#include "qos/abi/module_api.h"

#include <cstdint>
#include <span>

namespace pci::detail {

std::uint32_t init(const qos::module_api::Environment &)
{
	devices::scan();
	return 0;	// no devices is a list too
}

} // namespace pci::detail

bool pci::device(const std::uint32_t index, const std::span<char> out)
{
	const auto *found = devices::find(index);
	if (out.size() != sizeof(Device) || found == nullptr) {
		return false;
	}
	memcpy(out.data(), &found->device, sizeof(Device));
	return true;
}

bool pci::bar(const std::uint32_t device, const std::uint32_t index, const std::span<char> out)
{
	const auto *found = devices::find(device);
	if (out.size() != sizeof(Bar) || found == nullptr || index >= BARS || found->bars[index].size == 0) {
		return false;
	}
	memcpy(out.data(), &found->bars[index], sizeof(Bar));
	return true;
}

std::uint32_t pci::count()
{
	return devices::count();
}

std::uint32_t pci::read(const std::uint32_t bus, const std::uint32_t slot, const std::uint32_t function,
	const std::uint32_t offset)
{
	return config::is_valid(bus, slot, function, offset) ? config::read(bus, slot, function, offset) : NONE;
}

void pci::write(const std::uint32_t bus, const std::uint32_t slot, const std::uint32_t function, const std::uint32_t offset,
	const std::uint32_t value)
{
	if (config::is_valid(bus, slot, function, offset)) {
		config::write(bus, slot, function, offset, value);
	}
}

bool pci::enable_msi(const std::uint32_t device, const std::uint32_t address_low, const std::uint32_t address_high,
	const std::uint32_t data)
{
	const auto *found = devices::find(device);
	return found != nullptr && msi::enable(found->device, std::uint64_t{address_high} << 32 | address_low, data);
}

namespace pci::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>)>(pci::device)>("device"),
	qos::module_api::export_function<pci::count>("count"),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::uint32_t, std::span<char>)>(pci::bar)>("bar"),
	qos::module_api::export_function<pci::read>("read", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<pci::write>("write", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t)>(
		pci::enable_msi)>("enable_msi", qos::module_api::MODULES_ONLY),
};

} // namespace pci::detail

QOS_MODULE("pci", pci::detail::EXPORTS, pci::detail::init);
