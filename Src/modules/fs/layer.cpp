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
	entry.group = GROUP_LOWEST_OF_LAYERS;	// a layer's files are the caller's own (fs.h)
	memcpy(entry.name, name.data(), std::min(name.size(), sizeof(entry.name)));
	return entry;
}

std::string_view name_of(const std::string_view path)
{
	const auto slash = path.find('/');
	return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

bool same_flags(Layer &layer, const std::uint32_t program, const std::string_view path, const std::uint32_t flags)
{
	Entry entry;
	return layer.status(program, path, entry) && entry.type == Type::REGULAR && entry.flags == flags;
}

} // namespace fs::layers
