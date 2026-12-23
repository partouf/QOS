#include "copy.h"
#include "refusal.h"

#include "qos/modules/fs.h"
#include "qos/runtime/format.h"

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

namespace filetools::detail {

// Large: a file on QOS's own volume is one run of sectors, which may move
// as it grows, once per write that outgrows it
constexpr std::size_t PIECE_SIZE = 1024 * 1024;
constexpr std::uint32_t COPIED_FLAGS = fs::EXECUTABLE | fs::MODULE;

// to made, or cut to nothing if it is a file already
std::expected<void, std::string> make_empty(const std::string_view to)
{
	if (const auto entry = status_of(to)) {
		if (entry->type != fs::Type::REGULAR) {
			return std::unexpected{fmt::format("{} is not a file", shown(to))};
		}
		if (fs::truncate(to, 0)) {
			return {};
		}
	} else if (fs::create(to)) {
		return {};
	}
	return std::unexpected{why_refused(to).value_or(fmt::format("fs refused to write {} (its name, or no room)", shown(to)))};
}

// All of data written to to from offset on
std::expected<void, std::string> write_all(const std::string_view to, std::uint32_t offset, std::span<const char> data)
{
	while (!data.empty()) {
		const auto written = fs::write(to, offset, data);
		if (written == fs::NO_SIZE || written == 0) {
			return std::unexpected{fmt::format("writing {} failed after {} bytes (no room?)", shown(to), offset)};
		}
		offset += written;
		data = data.subspan(written);
	}
	return {};
}

} // namespace filetools::detail

namespace filetools {

std::expected<Copied, std::string> copy_file(const std::string_view from, const std::string_view to)
{
	const auto source = status_of(from);
	if (!source) {
		return std::unexpected{std::string{"no such file"}};
	}
	if (source->type == fs::Type::DIRECTORY) {
		return std::unexpected{std::string{"a directory (only files are copied)"}};
	}
	if (source->type != fs::Type::REGULAR) {
		return std::unexpected{std::string{"not a regular file"}};
	}
	if (from == to) {
		return std::unexpected{fmt::format("{} is the file itself", shown(to))};
	}
	if (auto made = detail::make_empty(to); !made) {
		return std::unexpected{made.error()};
	}
	std::vector<char> piece(std::min<std::size_t>(source->size, detail::PIECE_SIZE));
	std::uint32_t offset = 0;
	for (;;) {
		const auto count = fs::read(from, offset, std::span<char>{piece});
		if (count == fs::NO_SIZE) {
			return std::unexpected{fmt::format("reading failed after {} bytes", offset)};
		}
		if (count == 0) {
			break;
		}
		if (auto written = detail::write_all(to, offset, std::span<const char>{piece.data(), count}); !written) {
			return std::unexpected{written.error()};
		}
		offset += count;
	}
	const auto flags = source->flags & detail::COPIED_FLAGS;
	const auto target = status_of(to);
	if (target && (target->flags & detail::COPIED_FLAGS) == flags) {
		return Copied{false};
	}
	if (fs::set_flags(to, flags)) {
		return Copied{false};
	}
	if ((flags & fs::MODULE) != 0 && fs::set_flags(to, flags & ~fs::MODULE)) {
		return Copied{true};
	}
	return std::unexpected{fmt::format("copied, but fs refused to set the flags of {}", shown(to))};
}

} // namespace filetools
