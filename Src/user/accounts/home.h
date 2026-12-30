#pragma once
// A user's home directory, for useradd -m and sbin/sudod's first login
#include "qos/modules/userenv.h"

#include <string>

namespace accounts {

// Makes home with the directories above it, but not the first (/data: a
// volume that may be missing), and gives it to the user where files have
// owners (ext4). Why it couldn't; empty if it is there
std::string make_home(const std::string &home, const userenv::User &user);

// Makes the directories of path that aren't there, but not the first; the same answer
std::string make_directories(const std::string &path);

} // namespace accounts
