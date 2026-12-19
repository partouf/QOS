// The daemon's shared memory (shared_memory.h)

#include "shared_memory.h"

#include "qos/runtime/pages.h"

#include <algorithm>
#include <cstring>

extern "C" char __ctors_end[];	// the end of the program's image (Src/user/user.ld: after .bss)

namespace wayland::daemon::detail {

constexpr std::uint32_t PAGE = qos::runtime::PAGE_SIZE;
constexpr std::uintptr_t PAGES_END = 0x10000000;	// MAP_PAGES' range ends below the heap

constexpr std::uint64_t pages_for(const std::uint64_t bytes)
{
	return (bytes + PAGE - 1) / PAGE;
}

void unmap(Places &places, const std::uintptr_t start, const std::uint32_t pages)
{
	static_cast<void>(qos::runtime::unmap_pages(start, pages));
	places.give_back(start);
}

} // namespace wayland::daemon::detail

namespace wayland::daemon {

std::uintptr_t Places::take(const std::uint32_t pages)
{
	const auto size = std::uintptr_t{pages} * detail::PAGE;
	auto start = (reinterpret_cast<std::uintptr_t>(__ctors_end) + detail::PAGE - 1) / detail::PAGE * detail::PAGE;
	for (const auto &range : taken_) {
		if (start + size <= range.start) {
			break;
		}
		start = std::max(start, range.end);
	}
	if (pages == 0 || start + size > detail::PAGES_END || start + size < start) {
		return 0;
	}
	taken_.insert(std::ranges::upper_bound(taken_, start, {}, &Range::start), Range{start, start + size});
	return start;
}

void Places::give_back(const std::uintptr_t start)
{
	std::erase_if(taken_, [start](const Range &range) { return range.start == start; });
}

std::unique_ptr<SharedPool> SharedPool::map(Places &places, const std::uint32_t token, const std::uint32_t pages,
	const std::uint32_t size)
{
	if (size > std::uint64_t{pages} * detail::PAGE) {
		return nullptr;
	}
	const auto start = places.take(pages);
	if (start == 0) {
		return nullptr;
	}
	if (qos::runtime::map_shared_pages(start, pages, token) != qos::runtime::SharedMapping::MAPPED) {
		places.give_back(start);
		return nullptr;
	}
	return std::unique_ptr<SharedPool>{new SharedPool{places, token, start, pages, size}};
}

SharedPool::~SharedPool()
{
	detail::unmap(places_, start_, pages_);
}

bool SharedPool::read(const std::uint64_t offset, const std::span<std::byte> into)
{
	if (offset > size_ || into.size() > size_ - offset) {
		return false;
	}
	std::memcpy(into.data(), reinterpret_cast<const std::byte *>(start_ + offset), into.size());
	return true;
}

bool SharedPool::grow(const std::uint32_t size)
{
	const auto pages = detail::pages_for(size);
	if (pages <= pages_) {
		size_ = std::max(size_, size);
		return true;
	}
	const auto start = places_.take(static_cast<std::uint32_t>(pages));
	if (start == 0) {
		return false;
	}
	if (qos::runtime::map_shared_pages(start, static_cast<std::uint32_t>(pages), token_) != qos::runtime::SharedMapping::MAPPED) {
		places_.give_back(start);
		return false;
	}
	detail::unmap(places_, start_, pages_);
	start_ = start;
	pages_ = static_cast<std::uint32_t>(pages);
	size_ = size;
	return true;
}

std::unique_ptr<SharedCopy> SharedCopy::make(Places &places, const std::span<const std::byte> bytes)
{
	const auto pages = detail::pages_for(bytes.size());
	if (pages == 0 || pages > detail::PAGES_END / detail::PAGE) {
		return nullptr;
	}
	const auto token = qos::runtime::make_token();
	const auto start = token != 0 ? places.take(static_cast<std::uint32_t>(pages)) : 0;
	if (start == 0) {
		return nullptr;
	}
	if (qos::runtime::map_shared_pages(start, static_cast<std::uint32_t>(pages), token) != qos::runtime::SharedMapping::MAPPED) {
		places.give_back(start);
		return nullptr;
	}
	std::memcpy(reinterpret_cast<std::byte *>(start), bytes.data(), bytes.size());
	return std::unique_ptr<SharedCopy>{new SharedCopy{places, token, start, static_cast<std::uint32_t>(pages), bytes.size()}};
}

SharedCopy::~SharedCopy()
{
	detail::unmap(places_, start_, pages_);
}

bool SharedCopy::holds(const std::span<const std::byte> bytes) const
{
	return bytes.size() == size_ && std::memcmp(reinterpret_cast<const std::byte *>(start_), bytes.data(), size_) == 0;
}

std::optional<fs::Passed> SharedCopy::pass() const
{
	const auto token = qos::runtime::derive_token(token_, qos::syscall::Protection::READ_ONLY);
	if (token == 0) {
		return std::nullopt;
	}
	return fs::Passed{.kind = fs::PassedKind::MEMORY, .number = token, .pages = pages_};
}

const SharedCopy *SharedCopies::copy_of(const std::span<const std::byte> bytes)
{
	const auto found = std::ranges::find_if(copies_, [bytes](const auto &copy) { return copy->holds(bytes); });
	if (found != copies_.end()) {
		return found->get();
	}
	auto copy = SharedCopy::make(places_, bytes);
	if (!copy) {
		return nullptr;
	}
	copies_.push_back(std::move(copy));
	return copies_.back().get();
}

} // namespace wayland::daemon
