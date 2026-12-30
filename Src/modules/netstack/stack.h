#pragma once
// The stack's state (stack.cpp): its interfaces, bindings and TCP table,
// made and configured by start(), and step(), the stack's work (polling.h),
// which every waiting loop calls.
#include "link/interface.h"
#include "ip/ipv4.h"
#include "calls/ports.h"
#include "tcp/tcp_table.h"

#include "qos/modules/netstack.h"

#include <cstdint>
#include <optional>
#include <string_view>

namespace netstack::stack {

// Reads etc/network.conf and etc/tcp.conf, and starts taking IPv4 from the link
void start();
void step();

// A frame waits that no interrupt tells of (loopback's): the step going on,
// or the next, goes round again. From anywhere, with any lock held; a call
// that sent something outside a step then does step_if_wanted()
void want_step();
void step_if_wanted();

Interfaces &interfaces();
Ports &ports();
TcpTable &tcp();

// Whether address is a broadcast address of this host's networks (or
// 255.255.255.255), rather than one of its addresses
bool is_broadcast(ipv4::Address address);

// What etc/network.conf says about a driver's interface, and its address index
std::optional<InterfaceInfo> interface_info(std::string_view driver, std::uint32_t number);
std::optional<AddressInfo> address_info(std::string_view driver, std::uint32_t number, std::uint32_t index);

} // namespace netstack::stack
