// Shared libraries for programs (see qos/kernel/linker.h); the work is in
// detail/: the places every program shares (places.cpp), one link
// (link.cpp), its relocations (relocate.cpp) and where a library is found
// (search.cpp)
#include "qos/kernel/linker.h"

#include "detail/link.h"
#include "detail/places.h"

#include "qos/kernel/heap.h"
#include "qos/memory.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace qos::linker {

namespace detail {

Linked *make_linked(const std::uint32_t count)
{
	// the block: Linked, its libraries, its places (each part's alignment
	// is a pointer's: they follow one another)
	static_assert(sizeof(Linked) % alignof(arguments::Library) == 0);
	static_assert(sizeof(arguments::Library) % alignof(Place *) == 0);
	const std::uint64_t bytes = sizeof(Linked) + std::uint64_t{count} * (sizeof(arguments::Library) + sizeof(Place *));
	if (bytes > UINT32_MAX) {
		return nullptr;
	}
	auto *const block = static_cast<char *>(heap::allocate(static_cast<std::uint32_t>(bytes)));
	if (block == nullptr) {
		return nullptr;
	}
	auto *const linked = reinterpret_cast<Linked *>(block);
	linked->count = count;
	linked->libraries = reinterpret_cast<arguments::Library *>(block + sizeof(Linked));
	linked->places = reinterpret_cast<Place **>(block + sizeof(Linked) + count * sizeof(arguments::Library));
	return linked;
}

} // namespace detail

QOS_CALL bool link(const program::Files &files, const std::string_view path, const elf::ProgramHeader *headers,
	const std::uint32_t count, Linked *&linked, program::Failure &failure)
{
	linked = nullptr;
	failure.library.length = 0;
	detail::Link link{files, path, failure};
	return link.run(headers, count, linked);
}

QOS_CALL bool retain(const Linked *held, Linked *&copy)
{
	copy = nullptr;
	if (held == nullptr) {
		return true;
	}
	copy = detail::make_linked(held->count);
	if (copy == nullptr) {
		return false;
	}
	memcpy(copy->libraries, held->libraries, held->count * sizeof(arguments::Library));
	memcpy(copy->places, held->places, held->count * sizeof(detail::Place *));
	detail::retain_places({copy->places, copy->count});	// RESIDENT: the program copied uses them
	return true;
}

QOS_CALL void release(Linked *linked)
{
	if (linked == nullptr) {
		return;
	}
	for (auto *const place : std::span{linked->places, linked->count}) {
		detail::drop_place(*place);
	}
	heap::free(linked);
}

} // namespace qos::linker
