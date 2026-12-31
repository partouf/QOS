// sbin/update's client (client.cpp): sends a file to the daemon and prints
// its answer
#pragma once

#include <string_view>

namespace update::client {

// Install the file at path as target; the exit code: 0 installed, 1
// refused or failed
int install(std::string_view path, std::string_view target);

// Remove the network driver target (mods/NAME); the exit code as above
int remove(std::string_view target);

} // namespace update::client
