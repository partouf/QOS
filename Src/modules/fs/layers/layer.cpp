// What the layers of the module fs share (layer.h)
#include "layers/layer.h"

#include "qos/memory.h"

#include <algorithm>
#include <cstdint>
#include <string_view>

namespace fs::layers {

AccessResult Layer::access(const std::uint32_t program, const std::string_view path, const std::uint32_t wanted)
{
	Listed entry;
	return !status(program, path, entry) ? AccessResult::NOT_FOUND
		: (wanted & MAY_EXECUTE) == 0 || is_executable(entry) ? AccessResult::ALLOWED : AccessResult::REFUSED;
}

OwnershipResult Layer::set_ownership(std::string_view, const Ownership &)
{
	return OwnershipResult::NOT_KEPT;
}

bool Layer::keeps_links() const
{
	return false;
}

std::optional<std::string> Layer::read_links()
{
	return std::nullopt;
}

bool Layer::write_links(std::string_view)
{
	return false;
}

std::optional<LinkOnPath> Layer::link_on(std::string_view, bool)
{
	return std::nullopt;
}

LinkResult Layer::make_link(std::string_view, std::string_view)
{
	return LinkResult::NOT_ON_VOLUME;
}

Listed entry_named(const std::string_view name, const Type type, const std::uint64_t size)
{
	Listed entry;
	entry.type = type;
	entry.size = size;
	entry.clearance = CLEARANCE_LOWEST_OF_LAYERS;	// a layer's files are the caller's own (fs.h)
	entry.name = name;
	return entry;
}

bool is_executable(const Listed &entry)
{
	return entry.type == Type::DIRECTORY || (entry.flags & EXECUTABLE) != 0;
}

std::string_view name_of(const std::string_view path)
{
	const auto slash = path.find('/');
	return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

bool same_flags(Layer &layer, const std::uint32_t program, const std::string_view path, const std::uint32_t flags)
{
	Listed entry;
	return layer.status(program, path, entry) && entry.type == Type::REGULAR && entry.flags == flags;
}

} // namespace fs::layers
