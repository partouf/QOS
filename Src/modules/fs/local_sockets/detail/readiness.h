// What waiting programs ask for and what is ready (readiness.cpp; the
// lock is held)
#pragma once

#include "local_sockets/detail/socket_table.h"

namespace fs::local_sockets::detail {

std::uint32_t ready_events(const std::uint32_t program, const ::sockets::WaitFor &thing);
std::uint32_t look(const std::uint32_t program, const std::span<::sockets::WaitFor> things);

} // namespace fs::local_sockets::detail
