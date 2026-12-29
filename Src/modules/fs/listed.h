#pragma once
// An entry with its name, as the layers and the disk give it; the exports
// hand on its fields as an Entry and the name apart (fs_module.cpp)
#include "qos/modules/fs.h"

#include <cstdint>
#include <optional>
#include <string>

namespace fs {

struct Listed {
	Type type{};
	std::uint64_t size = 0;
	std::uint32_t flags = 0;
	std::uint32_t clearance = 0;
	std::uint32_t modified = 0;	// last written, seconds since 1970 (UTC); 0: not kept (QOS's volume)
	std::string name;	// as long as it is
	std::optional<Ownership> ownership;	// none: its volume keeps none
};

} // namespace fs
