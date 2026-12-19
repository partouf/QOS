#pragma once
// The system's names for user programs (libposix's uname and gethostname
// give the same): the host's name is the first line of etc/hostname
// (spaces around it dropped), "qos" if there is none; QOS has no version
// number yet (release "0").
//
//   const auto names = qos::runtime::system::names();	// names.host: "qos"

#include <string>

namespace qos::runtime::system {

struct Names {
	std::string system;	// "QOS"
	std::string host;	// etc/hostname's
	std::string release;	// "0"
	std::string version;	// "QOS"
	std::string machine;	// "i686", "x86_64" in the 64-bit image
};

[[nodiscard]] Names names();

} // namespace qos::runtime::system
