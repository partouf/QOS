#pragma once

// Every failure qosfs reports: main() prints the message and exits with 1.

#include <stdexcept>
#include <string>

namespace qosfs {

struct Error : std::runtime_error {
	explicit Error(const std::string &message) : std::runtime_error(message) {}
};

} // namespace qosfs
