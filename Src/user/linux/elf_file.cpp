// A static Linux program's file, loaded at the addresses it asks for
#include "elf_file.h"

#include "qos/runtime/pages.h"

#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

namespace linux_layer::elf_file::detail {

using namespace std::literals;

constexpr std::uint16_t TYPE_EXEC = 2;
constexpr std::uint16_t MACHINE_386 = 3;
constexpr std::uint32_t PT_LOAD = 1;
constexpr std::uint32_t PT_INTERP = 3;
constexpr std::uint32_t PF_X = 1;
constexpr std::uint32_t PF_W = 2;
constexpr std::uint32_t MAX_PROGRAM_HEADERS = 64;

struct Header {
	char ident[16];
	std::uint16_t type;
	std::uint16_t machine;
	std::uint32_t version;
	std::uint32_t entry;
	std::uint32_t program_headers;	// file offset
	std::uint32_t section_headers;
	std::uint32_t flags;
	std::uint16_t header_size;
	std::uint16_t program_header_size;
	std::uint16_t program_header_count;
	std::uint16_t section_header_size;
	std::uint16_t section_header_count;
	std::uint16_t section_names;
};
static_assert(sizeof(Header) == 52);

struct ProgramHeader {
	std::uint32_t type;
	std::uint32_t offset;
	std::uint32_t address;
	std::uint32_t physical;
	std::uint32_t file_size;
	std::uint32_t memory_size;
	std::uint32_t flags;
	std::uint32_t alignment;
};
static_assert(sizeof(ProgramHeader) == 32);

struct Close {
	void operator()(std::FILE *file) const { std::fclose(file); }
};
using File = std::unique_ptr<std::FILE, Close>;

bool read_at(std::FILE *file, const std::uint32_t offset, void *into, const std::uint32_t size)
{
	return std::fseek(file, static_cast<long>(offset), SEEK_SET) == 0 && std::fread(into, 1, size, file) == size;
}

constexpr std::uintptr_t page_of(const std::uintptr_t address) { return address & ~(qos::runtime::PAGE_SIZE - 1); }

std::uint32_t pages_of(const ProgramHeader &segment)
{
	const auto end = segment.address + segment.memory_size;
	return (end - page_of(segment.address) + qos::runtime::PAGE_SIZE - 1) / qos::runtime::PAGE_SIZE;
}

qos::syscall::Protection protection_of(const ProgramHeader &segment)
{
	return (segment.flags & PF_X) != 0 ? qos::syscall::Protection::EXECUTABLE
		: (segment.flags & PF_W) != 0 ? qos::syscall::Protection::WRITABLE : qos::syscall::Protection::READ_ONLY;
}

bool holds(const ProgramHeader &segment, const std::uint32_t offset, const std::uint32_t size)
{
	return offset >= segment.offset && offset - segment.offset + size <= segment.file_size;
}

} // namespace linux_layer::elf_file::detail

namespace linux_layer::elf_file {

std::expected<Image, std::string_view> load(const char *path)
{
	using namespace std::literals;
	const detail::File file{std::fopen(path, "rb")};
	if (file == nullptr) {
		return std::unexpected{NO_FILE};
	}
	detail::Header header;
	if (!detail::read_at(file.get(), 0, &header, sizeof(header)) || std::memcmp(header.ident, "\x7f" "ELF\1\1", 6) != 0
		|| header.machine != detail::MACHINE_386 || header.program_header_size != sizeof(detail::ProgramHeader)
		|| header.program_header_count > detail::MAX_PROGRAM_HEADERS) {
		return std::unexpected{"not a 32-bit x86 program"sv};
	}
	if (header.type != detail::TYPE_EXEC) {
		return std::unexpected{"position-independent: not supported yet"sv};
	}
	std::vector<detail::ProgramHeader> segments(header.program_header_count);
	const auto headers_size = static_cast<std::uint32_t>(segments.size() * sizeof(detail::ProgramHeader));
	if (!detail::read_at(file.get(), header.program_headers, segments.data(), headers_size)) {
		return std::unexpected{"can't be read"sv};
	}
	Image image{.entry = header.entry, .program_headers = 0, .program_header_count = header.program_header_count, .end = 0};
	for (const auto &segment : segments) {
		if (segment.type == detail::PT_INTERP) {
			return std::unexpected{"needs shared libraries: not supported yet"sv};
		}
		if (segment.type != detail::PT_LOAD || segment.memory_size == 0) {
			continue;
		}
		const auto start = detail::page_of(segment.address);
		if (segment.file_size > segment.memory_size || segment.address + segment.memory_size < segment.address
			|| !qos::runtime::map_pages(start, detail::pages_of(segment))) {
			return std::unexpected{"no room for it at its addresses"sv};
		}
		if (!detail::read_at(file.get(), segment.offset, reinterpret_cast<void *>(segment.address), segment.file_size)) {
			return std::unexpected{"can't be read"sv};
		}
		if (!qos::runtime::protect_pages(start, detail::pages_of(segment), detail::protection_of(segment))) {
			return std::unexpected{"its pages can't be protected"sv};
		}
		if (detail::holds(segment, header.program_headers, headers_size)) {
			image.program_headers = segment.address + (header.program_headers - segment.offset);
		}
		const auto end = segment.address + segment.memory_size;
		image.end = end > image.end ? end : image.end;
	}
	return image;
}

} // namespace linux_layer::elf_file
