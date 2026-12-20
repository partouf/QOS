// memfd_create and what goes with it (see shared_memory.h)
#include "shared_memory.h"

#include "qos/runtime/pages.h"
#include "per_file.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

extern "C" char __ctors_end[];	// the end of the program's image (Src/user/user.ld: after .bss)

namespace qos::posix::shared_memory::detail {

constexpr std::uint32_t PAGE = qos::runtime::PAGE_SIZE;
constexpr std::uintptr_t PAGES_END = 0x10000000;	// MAP_PAGES' range ends below the heap

struct Memory {
	std::uint32_t token;	// the one this program maps with (claimed by it once mapped)
	bool is_creator;	// made here: tokens for others are derived from it
	bool is_writable;
	std::uintptr_t home;	// where the block is mapped for read and write (0: no pages yet)
	std::uint32_t pages;	// the block's, mapped at home
	std::uint64_t size;	// as ftruncate set it (bytes)
	std::uint64_t position;
};
constinit PerFile<Memory> memories;

Memory &memory_of(const descriptors::OpenFile file) { return memories[descriptors::index_of(file)]; }

// Placement by default: ranges after the program's image, kept here
struct Range {
	std::uintptr_t start;
	std::uintptr_t end;
};
std::vector<Range> *placed;	// made at the first

std::uintptr_t place_after_image(const std::uint32_t pages)
{
	if (placed == nullptr) {
		placed = new std::vector<Range>;
	}
	const auto size = std::uintptr_t{pages} * PAGE;
	auto start = (reinterpret_cast<std::uintptr_t>(__ctors_end) + PAGE - 1) / PAGE * PAGE;
	for (const auto &range : *placed) {	// in address order
		if (start + size <= range.start) {
			break;
		}
		start = std::max(start, range.end);
	}
	if (start + size > PAGES_END || start + size < start) {
		return 0;
	}
	placed->insert(std::ranges::upper_bound(*placed, start, {}, &Range::start), Range{start, start + size});
	return start;
}

void release_after_image(const std::uintptr_t start, const std::uint32_t)
{
	if (placed != nullptr) {
		std::erase_if(*placed, [start](const Range &range) { return range.start == start; });
	}
}

Place place = place_after_image;
Release release = release_after_image;

// The maps mmap made (shared_memory::map)
struct Map {
	std::uintptr_t start;	// of the block's mapping
	std::uint32_t pages;
	std::uintptr_t given;	// what mmap returned (start + offset)
};
std::vector<Map> *maps;

constexpr std::uint32_t pages_for(const std::uint64_t bytes) { return static_cast<std::uint32_t>((bytes + PAGE - 1) / PAGE); }

// The block mapped whole somewhere new (with more pages there: it grows
// to them); the address, 0 if not
std::uintptr_t map_block(const std::uint32_t token, const std::uint32_t pages, const std::uint32_t grown_to)
{
	const auto start = place(grown_to);
	if (start == 0) {
		return 0;
	}
	const bool is_mapped = qos::runtime::map_shared_pages(start, pages, token) == qos::runtime::SharedMapping::MAPPED;
	if (is_mapped && (grown_to == pages
		|| qos::runtime::map_shared_pages(start, grown_to, token) == qos::runtime::SharedMapping::MAPPED)) {
		return start;
	}
	if (is_mapped) {
		static_cast<void>(qos::runtime::unmap_pages(start, pages));
	}
	release(start, grown_to);
	return 0;
}

// At least pages pages for it (its block grows; a new home: the pages after
// the old one may be someone else's); false if not
bool grow(Memory &memory, const std::uint32_t pages)
{
	if (pages <= memory.pages) {
		return true;
	}
	if (!memory.is_writable) {
		return false;
	}
	const auto start = memory.pages == 0 ? map_block(memory.token, pages, pages)
		: map_block(memory.token, memory.pages, pages);
	if (start == 0) {
		return false;
	}
	if (memory.home != 0) {
		static_cast<void>(qos::runtime::unmap_pages(memory.home, memory.pages));
		release(memory.home, memory.pages);
	}
	memory.home = start;
	memory.pages = pages;
	return true;
}

ssize_t memory_read(const descriptors::OpenFile file, const std::span<char> into)
{
	auto &memory = memory_of(file);
	if (memory.position >= memory.size) {
		return 0;
	}
	const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(into.size(), memory.size - memory.position));
	memcpy(into.data(), reinterpret_cast<const char *>(memory.home + memory.position), count);
	memory.position += count;
	return static_cast<ssize_t>(count);
}

ssize_t memory_write(const descriptors::OpenFile file, const std::span<const char> from)
{
	auto &memory = memory_of(file);
	const auto end = memory.position + from.size();
	if (!memory.is_writable) {
		return descriptors::failed(EBADF);
	}
	if (!grow(memory, pages_for(end))) {
		return descriptors::failed(ENOSPC);
	}
	memcpy(reinterpret_cast<char *>(memory.home + memory.position), from.data(), from.size());
	memory.position = end;
	memory.size = std::max(memory.size, end);
	return static_cast<ssize_t>(from.size());
}

int memory_close(const descriptors::OpenFile file)
{
	auto &memory = memory_of(file);
	if (memory.home != 0) {	// the block stays as long as maps of it do
		static_cast<void>(qos::runtime::unmap_pages(memory.home, memory.pages));
		release(memory.home, memory.pages);
	}
	memory = Memory{};
	return 0;
}

off_t memory_seek(const descriptors::OpenFile file, const off_t offset, const int whence)
{
	auto &memory = memory_of(file);
	const auto base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? static_cast<off_t>(memory.position)
		: static_cast<off_t>(memory.size);
	if ((whence != SEEK_SET && whence != SEEK_CUR && whence != SEEK_END) || base + offset < 0) {
		return descriptors::failed(EINVAL);
	}
	memory.position = static_cast<std::uint64_t>(base + offset);
	return static_cast<off_t>(memory.position);
}

int memory_status(const descriptors::OpenFile file, struct stat *status)
{
	*status = {};
	status->st_mode = S_IFREG | S_IRUSR | (memory_of(file).is_writable ? S_IWUSR : 0);
	status->st_size = static_cast<off_t>(memory_of(file).size);
	status->st_nlink = 1;
	status->st_blksize = PAGE;
	return 0;
}

int memory_access_mode(const descriptors::OpenFile file) { return memory_of(file).is_writable ? O_RDWR : O_RDONLY; }

short memory_readiness(const descriptors::OpenFile, const short events) { return static_cast<short>(events & (POLLIN | POLLOUT)); }

// A new descriptor for memory; -1 (errno) if there is none
int new_descriptor(const Memory &memory)
{
	const int fd = descriptors::allocate(OPERATIONS);
	if (fd >= 0) {
		memory_of(descriptors::open_file_of(fd)) = memory;
	}
	return fd;
}

Memory *memory_behind(const int fd)
{
	return descriptors::operations_of(fd) == &OPERATIONS ? &memory_of(descriptors::open_file_of(fd)) : nullptr;
}

} // namespace qos::posix::shared_memory::detail

namespace qos::posix::shared_memory {

constinit const descriptors::Operations OPERATIONS{
	.read = detail::memory_read,
	.write = detail::memory_write,
	.close = detail::memory_close,
	.seek = detail::memory_seek,
	.status = detail::memory_status,
	.access_mode = detail::memory_access_mode,
	.readiness = detail::memory_readiness,
	.is_terminal = nullptr,
	.wait_on = nullptr,
};

void set_placement(const Place place, const Release release)
{
	detail::place = place;
	detail::release = release;
}

bool token_for_another(const int fd, std::uint32_t &token, std::uint32_t &pages)
{
	const auto *memory = detail::memory_behind(fd);
	if (memory == nullptr || !memory->is_creator) {
		return false;
	}
	token = qos::runtime::derive_token(memory->token,
		memory->is_writable ? qos::syscall::Protection::WRITABLE : qos::syscall::Protection::READ_ONLY);
	pages = memory->pages;
	return token != 0;
}

int adopt(const std::uint32_t token, const std::uint32_t pages)
{
	if (pages == 0) {
		return descriptors::failed(EINVAL);
	}
	const auto home = detail::map_block(token, pages, pages);
	if (home == 0) {
		return descriptors::failed(EINVAL);
	}
	// writable as the token is: a read-only token's pages refuse it
	const bool is_writable = qos::runtime::protect_pages(home, pages, qos::syscall::Protection::WRITABLE);
	const int fd = detail::new_descriptor({token, false, is_writable, home, pages, std::uint64_t{pages} * detail::PAGE, 0});
	if (fd < 0) {
		static_cast<void>(qos::runtime::unmap_pages(home, pages));
		detail::release(home, pages);
	}
	return fd;
}

void *map(const int fd, const std::size_t length, const int protection, const int flags, const off_t offset)
{
	const auto *memory = detail::memory_behind(fd);
	const auto bytes = std::uint64_t{memory != nullptr ? memory->pages : 0} * detail::PAGE;
	if (memory == nullptr || offset < 0 || offset % detail::PAGE != 0 || length == 0
		|| static_cast<std::uint64_t>(offset) + length > bytes) {
		errno = memory == nullptr ? EBADF : EINVAL;
		return MAP_FAILED;
	}
	if ((protection & PROT_WRITE) != 0 && (flags & MAP_PRIVATE) != 0) {	// a copy of its own
		void *copy = mmap(nullptr, length, protection, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (copy != MAP_FAILED) {
			memcpy(copy, reinterpret_cast<const void *>(memory->home + static_cast<std::uintptr_t>(offset)), length);
		}
		return copy;
	}
	if ((protection & PROT_WRITE) != 0 && !memory->is_writable) {
		errno = EACCES;
		return MAP_FAILED;
	}
	const auto start = detail::map_block(memory->token, memory->pages, memory->pages);
	if (start == 0) {
		errno = ENOMEM;
		return MAP_FAILED;
	}
	if ((protection & PROT_WRITE) == 0 && memory->is_writable) {
		static_cast<void>(qos::runtime::protect_pages(start, memory->pages, qos::syscall::Protection::READ_ONLY));	// not with threads
	}
	if (detail::maps == nullptr) {
		detail::maps = new std::vector<detail::Map>;
	}
	const auto given = start + static_cast<std::uintptr_t>(offset);
	detail::maps->push_back({start, memory->pages, given});
	return reinterpret_cast<void *>(given);
}

bool unmap(const std::uintptr_t address)
{
	if (detail::maps == nullptr) {
		return false;
	}
	const auto found = std::ranges::find(*detail::maps, address, &detail::Map::given);
	if (found == detail::maps->end()) {
		return false;
	}
	static_cast<void>(qos::runtime::unmap_pages(found->start, found->pages));
	detail::release(found->start, found->pages);
	detail::maps->erase(found);
	return true;
}

int resize(const int fd, const off_t length)
{
	auto *memory = detail::memory_behind(fd);
	if (memory == nullptr || length < 0) {
		return descriptors::failed(memory == nullptr ? EBADF : EINVAL);
	}
	if (!detail::grow(*memory, detail::pages_for(static_cast<std::uint64_t>(length)))) {
		return descriptors::failed(memory->is_writable ? ENOMEM : EINVAL);
	}
	if (static_cast<std::uint64_t>(length) < memory->size) {	// the pages stay: what was cut reads as zeros again
		memset(reinterpret_cast<char *>(memory->home + static_cast<std::uintptr_t>(length)), 0,
			static_cast<std::size_t>(memory->size - static_cast<std::uint64_t>(length)));
	}
	memory->size = static_cast<std::uint64_t>(length);
	return 0;
}

} // namespace qos::posix::shared_memory

int memfd_create(const char *, const unsigned int flags)
{
	namespace detail = qos::posix::shared_memory::detail;
	if ((flags & ~(MFD_CLOEXEC | MFD_ALLOW_SEALING)) != 0) {
		return qos::posix::descriptors::failed(EINVAL);
	}
	const auto token = qos::runtime::make_token();
	if (token == 0) {
		return qos::posix::descriptors::failed(ENOMEM);
	}
	return detail::new_descriptor({token, true, true, 0, 0, 0, 0});	// a token never mapped goes with the program
}
