#pragma once

// The programs this one started with fork or posix_spawn and hasn't waited
// for yet (children.cpp: waitpid, wait, wait3)
#include <cstdint>

namespace qos::posix::children {

void add(std::uint32_t program);

// In a copy of the program (fork): the original's aren't its own
void forget();

} // namespace qos::posix::children
