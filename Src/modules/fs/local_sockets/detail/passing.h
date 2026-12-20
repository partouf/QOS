// Things passed over a stream (passing.cpp): their holds on the way, and
// on arrival (the lock is held)
#pragma once

#include "local_sockets/detail/socket_table.h"

namespace fs::local_sockets::detail {

void let_go_in_flight(const Passed &thing);
void drop_passed(Ring &ring);
bool is_passable(const std::uint32_t program, const Passed &thing, const std::uint32_t index);
void hold_arrived(const std::uint32_t program, const What what, const std::uint32_t number);

} // namespace fs::local_sockets::detail
