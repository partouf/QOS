// Network interfaces (<ifaddrs.h>, <net/if.h>): netdev's devices, with the
// addresses netstack has for them (etc/network.conf), as bin/ifconfig shows
// them. A file of its own: only programs that ask link netdev and netstack.
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#include "qos/modules/netdev.h"
#include "qos/modules/netstack.h"

#include <cstdint>
#include <cstring>
#include <optional>
#include <string>

namespace qos::posix::interfaces::detail {

// One entry of getifaddrs' list, with what it points to, in one block
struct Block {
	ifaddrs entry;
	sockaddr_in address;
	sockaddr_in netmask;
	sockaddr_in broadcast;
	char name[IF_NAMESIZE];
};

// The interface's name: "e1000_0" (cut to fit, with its '\0')
void name_into(const netdev::Device &device, char (&name)[IF_NAMESIZE])
{
	const auto text = std::string{device.driver_view()} + '_' + std::to_string(device.number);
	const auto length = text.size() < IF_NAMESIZE - 1 ? text.size() : IF_NAMESIZE - 1;
	std::memcpy(name, text.data(), length);
	name[length] = '\0';
}

sockaddr_in socket_address(const std::uint32_t host_order)
{
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(host_order);
	return address;
}

std::uint32_t host_order(const netstack::Address &address)
{
	const auto &octets = address.octets;
	return (std::uint32_t{octets[0]} << 24) | (std::uint32_t{octets[1]} << 16) | (std::uint32_t{octets[2]} << 8) | octets[3];
}

// A new entry for device, with address (nothing: none) and flags; nullptr
// if there is no memory
Block *make(const netdev::Device &device, const std::optional<netstack::AddressInfo> &address, const unsigned int flags)
{
	auto *const block = static_cast<Block *>(calloc(1, sizeof(Block)));
	if (block == nullptr) {
		return nullptr;
	}
	name_into(device, block->name);
	block->entry.ifa_name = block->name;
	block->entry.ifa_flags = flags;
	if (address) {
		const auto own = host_order(address->address);
		const auto mask = address->prefix_length == 0 ? 0 : ~std::uint32_t{0} << (32 - address->prefix_length);
		block->address = socket_address(own);
		block->netmask = socket_address(mask);
		block->broadcast = socket_address(own | ~mask);
		block->entry.ifa_addr = reinterpret_cast<sockaddr *>(&block->address);
		block->entry.ifa_netmask = reinterpret_cast<sockaddr *>(&block->netmask);
		block->entry.ifa_broadaddr = reinterpret_cast<sockaddr *>(&block->broadcast);
	}
	return block;
}

// The device with index (from 1, as if_nametoindex gives it)
std::optional<netdev::Device> device_at(const unsigned int index)
{
	netdev::Device device;
	if (index == 0 || !netdev::device(index - 1, device)) {
		return std::nullopt;
	}
	return device;
}

} // namespace qos::posix::interfaces::detail

int getifaddrs(ifaddrs **list)
{
	namespace detail = qos::posix::interfaces::detail;
	ifaddrs *first = nullptr;
	ifaddrs **next = &first;
	const auto append = [&next](detail::Block *block) {
		*next = &block->entry;
		next = &block->entry.ifa_next;
	};
	netdev::Device device;
	for (std::uint32_t index = 0; netdev::device(index, device); ++index) {
		netstack::InterfaceInfo info;
		const bool is_configured = netstack::interface(device.driver_view(), device.number, info);
		const unsigned int flags = (is_configured ? IFF_UP | IFF_BROADCAST : 0) | (device.is_link_up ? IFF_RUNNING : 0);
		netstack::AddressInfo address;
		std::uint32_t addresses = 0;
		while (is_configured && netstack::address(device.driver_view(), device.number, addresses, address)) {
			auto *const block = detail::make(device, address, flags);
			if (block == nullptr) {
				freeifaddrs(first);
				errno = ENOMEM;
				return -1;
			}
			append(block);
			++addresses;
		}
		if (addresses == 0) {
			auto *const block = detail::make(device, std::nullopt, flags);
			if (block == nullptr) {
				freeifaddrs(first);
				errno = ENOMEM;
				return -1;
			}
			append(block);
		}
	}
	*list = first;
	return 0;
}

void freeifaddrs(ifaddrs *list)
{
	while (list != nullptr) {
		auto *const next = list->ifa_next;
		free(list);	// the entry is the start of its Block
		list = next;
	}
}

unsigned int if_nametoindex(const char *name)
{
	namespace detail = qos::posix::interfaces::detail;
	netdev::Device device;
	for (std::uint32_t index = 0; netdev::device(index, device); ++index) {
		char own[IF_NAMESIZE];
		detail::name_into(device, own);
		if (std::strcmp(own, name) == 0) {
			return index + 1;
		}
	}
	errno = ENXIO;
	return 0;
}

char *if_indextoname(const unsigned int index, char *name)
{
	namespace detail = qos::posix::interfaces::detail;
	const auto device = detail::device_at(index);
	if (!device) {
		errno = ENXIO;
		return nullptr;
	}
	char own[IF_NAMESIZE];
	detail::name_into(*device, own);
	std::memcpy(name, own, IF_NAMESIZE);
	return name;
}
