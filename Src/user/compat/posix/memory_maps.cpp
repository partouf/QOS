// mmap and munmap for anonymous memory (MAP_ANONYMOUS, private or shared:
// fork's copy gets its own), from the heap: whole pages, page-aligned,
// zeroed; a memfd_create descriptor's is shared_memory.h's. QOS maps no
// files into memory (another descriptor is ENODEV) and takes no address (MAP_FIXED: EINVAL); the protection isn't
// enforced (the heap is read and write). munmap may give back a map in
// pieces (Zig's page allocator shrinks a map from its end): the memory
// goes back to the heap once all of it is unmapped.
#include "descriptors.h"
#include "shared_memory.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace qos::posix::memory_maps::detail {

constexpr std::size_t PAGE_SIZE = 4096;

struct Map {
	std::uintptr_t start;
	std::size_t length;	// whole pages
	std::size_t unmapped;	// of it, given back so far
};

std::vector<Map> *maps;	// made at the first mmap

std::size_t whole_pages(const std::size_t length)
{
	return (length + PAGE_SIZE - 1) / PAGE_SIZE * PAGE_SIZE;
}

} // namespace qos::posix::memory_maps::detail

void *mmap(void *, const size_t length, const int protection, const int flags, const int fd, const off_t offset)
{
	namespace detail = qos::posix::memory_maps::detail;
	if ((flags & MAP_ANONYMOUS) == 0 && qos::posix::descriptors::operations_of(fd) == &qos::posix::shared_memory::OPERATIONS) {
		return qos::posix::shared_memory::map(fd, length, protection, flags, offset);
	}
	if ((flags & MAP_ANONYMOUS) == 0 || fd != -1) {
		errno = (flags & MAP_ANONYMOUS) == 0 ? ENODEV : EINVAL;
		return MAP_FAILED;
	}
	if (length == 0 || (flags & MAP_FIXED) != 0) {
		errno = EINVAL;
		return MAP_FAILED;
	}
	const auto size = detail::whole_pages(length);
	void *memory = aligned_alloc(detail::PAGE_SIZE, size);
	if (memory == nullptr) {
		errno = ENOMEM;
		return MAP_FAILED;
	}
	if (detail::maps == nullptr) {
		detail::maps = new std::vector<detail::Map>;
	}
	detail::maps->push_back({reinterpret_cast<std::uintptr_t>(memory), size, 0});
	memset(memory, 0, size);
	return memory;
}

int munmap(void *address, const size_t length)
{
	namespace detail = qos::posix::memory_maps::detail;
	const auto start = reinterpret_cast<std::uintptr_t>(address);
	if (qos::posix::shared_memory::unmap(start)) {
		return 0;
	}
	if (length == 0 || start % detail::PAGE_SIZE != 0 || detail::maps == nullptr) {
		return qos::posix::descriptors::failed(EINVAL);
	}
	for (auto map = detail::maps->begin(); map != detail::maps->end(); ++map) {
		if (start < map->start || start >= map->start + map->length) {
			continue;
		}
		const auto end = start + detail::whole_pages(length);
		map->unmapped += (end < map->start + map->length ? end : map->start + map->length) - start;
		if (map->unmapped >= map->length) {
			free(reinterpret_cast<void *>(map->start));
			detail::maps->erase(map);
		}
		return 0;
	}
	return 0;	// as POSIX: nothing mapped there is no error
}
