// Socket options' values: ints, times, the flags a socket keeps
// (socket_options.cpp)
#pragma once

#include "sockets/detail/socket_record.h"

#include <sys/socket.h>
#include <sys/time.h>

#include <cstddef>
#include <cstdint>
#include <optional>

namespace qos::posix::sockets::detail {

namespace descriptors = qos::posix::descriptors;

std::optional<int> int_option(const void *value, const socklen_t length);
int give_option(const void *value, const std::size_t size, void *into, socklen_t *length);
std::uint32_t milliseconds_of(const timeval &time);
timeval timeval_of(const std::uint32_t ms);
bool *flag_option(Socket &socket, const int level, const int name);

} // namespace qos::posix::sockets::detail
