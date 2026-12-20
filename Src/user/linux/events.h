// The Linux system calls for epoll and eventfd, on libposix's
// (Src/user/compat/posix/events: their kinds of descriptor); epoll_wait is
// waiting.h's
#pragma once

#include <cstdint>

namespace linux_layer::events {

std::int32_t create_epoll(std::uint32_t flags);	// epoll_create1 (epoll_create: flags 0)
std::int32_t control_epoll(std::int32_t epoll, std::uint32_t operation, std::int32_t descriptor, void *event);	// epoll_ctl
std::int32_t create_counter(std::uint32_t initial, std::uint32_t flags);	// eventfd2 (eventfd: flags 0)

} // namespace linux_layer::events
