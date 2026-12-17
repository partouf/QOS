// Finding a disk in a device's configuration descriptor (see disk_interface.h)
#include "disk_interface.h"

#include <cstdint>
#include <cstring>
#include <optional>
#include <span>

namespace usb {

std::optional<DiskInterface> DiskInterface::find(const std::span<const std::uint8_t> configuration)
{
	constexpr std::uint32_t HEADER = 9;
	if (configuration.size() < HEADER) {
		return std::nullopt;
	}
	DiskInterface found{};
	found.configuration = configuration[5];
	bool is_disk = false;
	for (std::size_t at = 0; at + 2 <= configuration.size();) {
		const auto rest = configuration.subspan(at);
		const std::uint32_t length = rest[0];
		if (length < 2 || length > rest.size()) {
			break;
		}
		if (rest[1] == standard::DESCRIPTOR_INTERFACE && length >= sizeof(standard::InterfaceDescriptor)) {
			standard::InterfaceDescriptor interface;
			memcpy(&interface, rest.data(), sizeof(interface));
			is_disk = interface.alternate == 0 && interface.interface_class == standard::CLASS_STORAGE
				&& interface.subclass == standard::STORAGE_SUBCLASS_SCSI
				&& interface.protocol == standard::STORAGE_PROTOCOL_BULK_ONLY;
			found.number = interface.number;
			found.out = {};
			found.in = {};
		} else if (rest[1] == standard::DESCRIPTOR_ENDPOINT && is_disk && length >= sizeof(standard::EndpointDescriptor)) {
			standard::EndpointDescriptor endpoint;
			memcpy(&endpoint, rest.data(), sizeof(endpoint));
			if ((endpoint.attributes & 3) == standard::TRANSFER_BULK && (endpoint.max_packet & 0x7FF) != 0) {
				((endpoint.address & standard::ENDPOINT_IN) != 0 ? found.in : found.out) = endpoint;
			}
			if (found.in.length != 0 && found.out.length != 0) {
				return found;
			}
		}
		at += length;
	}
	return std::nullopt;
}

} // namespace usb
