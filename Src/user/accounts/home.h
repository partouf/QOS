#pragma once
// A user's home directory, for useradd -m and sbin/sudod's first login
#include <string>

namespace accounts {

// Makes home with the directories above it, but not the first (/data: a
// volume that may be missing). Why it couldn't; empty if it is there
std::string make_home(const std::string &home);

} // namespace accounts
