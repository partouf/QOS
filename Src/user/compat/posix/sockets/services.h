#pragma once

// Service names and their ports, for getaddrinfo and getnameinfo: a short
// fixed list of well-known ones (no etc/services yet). Pure.

#include <cstdint>
#include <optional>
#include <string_view>

namespace qos::posix::services {

// The port of a service name, or of a decimal number up to 65535
[[nodiscard]] std::optional<std::uint16_t> port_of(std::string_view service);

// The name of a well-known port, empty if it has none
[[nodiscard]] std::string_view name_of(std::uint16_t port);

} // namespace qos::posix::services
