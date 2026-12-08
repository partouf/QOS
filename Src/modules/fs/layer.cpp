// What the layers of the module fs share (layer.h)
#include "layer.h"

#include "qos/memory.h"

#include <algorithm>
#include <cstdint>
#include <string_view>

namespace fs::layers {

Entry entry_named(const std::string_view name, const Type type, const std::uint32_t size)
{
	Entry entry{};
	entry.type = type;
	entry.size = size;
	entry.name_length = static_cast<std::uint32_t>(name.size());
	memcpy(entry.name, name.data(), std::min(name.size(), sizeof(entry.name)));
	return entry;
}

} // namespace fs::layers
