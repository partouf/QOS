// The ring 0 module netdev: the network devices by driver and number
// (interface: qos/modules/netdev.h; the table: table.cpp). This file holds
// the exports; a device crosses them as its address (std::uintptr_t, 0:
// none).
#include "table.h"

#include "qos/memory.h"
#include "qos/net/network_device.h"
#include "qos/modules/netdev.h"
#include "qos/abi/module_api.h"

#include <cstdint>
#include <span>
#include <string_view>

bool netdev::add(const std::string_view driver, const std::uint32_t number, const std::uintptr_t device)
{
	return device != 0 && table::add(driver, number, *reinterpret_cast<qos::net::NetworkDevice *>(device));
}

std::uintptr_t netdev::find(const std::string_view driver, const std::uint32_t number)
{
	return reinterpret_cast<std::uintptr_t>(table::find(driver, number));
}

bool netdev::device(const std::uint32_t index, const std::span<char> out)
{
	const auto found = table::describe(index);
	if (out.size() != sizeof(Device) || !found) {
		return false;
	}
	memcpy(out.data(), &*found, sizeof(Device));
	return true;
}

namespace netdev::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<netdev::add>("add", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<netdev::find>("find", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>)>(netdev::device)>("device"),
};

} // namespace netdev::detail

QOS_MODULE("netdev", netdev::detail::EXPORTS, nullptr);
