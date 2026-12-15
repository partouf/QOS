// A static Linux program's file, loaded at the addresses it asks for
#include "elf_file.h"

#include "qos/runtime/pages.h"

#include <bitset>
#include <cstdio>
#include <cstring>

namespace linux_layer::elf_file::detail {

using namespace std::literals;

constexpr std::uint16_t TYPE_EXEC = 2;
constexpr std::uint16_t MACHINE_386 = 3;
constexpr std::uint32_t PT_LOAD = 1;
constexpr std::uint32_t PT_INTERP = 3;
constexpr std::uint32_t PT_NOTE = 4;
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

// The pages mapped for Linux programs, by number: QOS takes none back, so
// the next program gets them again (those it doesn't need stay, empty)
constexpr std::uintptr_t PAGES_END = 0x10000000;	// MAP_PAGES' range
std::bitset<PAGES_END / qos::runtime::PAGE_SIZE> mapped;

// function(first page's address, count) for each run of pages in [start, end)
// that are mapped, or aren't; false as soon as it says so
template <typename Function>
bool for_runs(const std::uintptr_t start, const std::uintptr_t end, const bool are_mapped, const Function function)
{
	const auto last = end / qos::runtime::PAGE_SIZE;
	for (auto page = start / qos::runtime::PAGE_SIZE; page < last;) {
		if (mapped[page] != are_mapped) {
			++page;
			continue;
		}
		const auto first = page;
		while (page < last && mapped[page] == are_mapped) {
			++page;
		}
		if (!function(first * qos::runtime::PAGE_SIZE, static_cast<std::uint32_t>(page - first))) {
			return false;
		}
	}
	return true;
}

// Nothing of the program before is left in them, or can be run or written
bool clear()
{
	return for_runs(0, PAGES_END, true, [](const std::uintptr_t start, const std::uint32_t count) {
		if (!qos::runtime::protect_pages(start, count, qos::syscall::Protection::WRITABLE)) {
			return false;
		}
		std::memset(reinterpret_cast<void *>(start), 0, count * qos::runtime::PAGE_SIZE);
		return qos::runtime::protect_pages(start, count, qos::syscall::Protection::READ_ONLY);
	});
}

// The pages of [start, start + count) there and writable
bool make_room(const std::uintptr_t start, const std::uint32_t count)
{
	const auto end = start + std::uint64_t{count} * qos::runtime::PAGE_SIZE;
	if (end > PAGES_END) {
		return false;
	}
	return for_runs(start, static_cast<std::uintptr_t>(end), true, [](const std::uintptr_t at, const std::uint32_t pages) {
		return qos::runtime::protect_pages(at, pages, qos::syscall::Protection::WRITABLE);
	}) && for_runs(start, static_cast<std::uintptr_t>(end), false, [](const std::uintptr_t at, const std::uint32_t pages) {
		if (!qos::runtime::map_pages(at, pages)) {
			return false;
		}
		for (std::uint32_t i = 0; i < pages; ++i) {
			mapped.set(at / qos::runtime::PAGE_SIZE + i);
		}
		return true;
	});
}

// Whether a note segment is QOS's (its sizes and type before the owner)
bool is_qos_note(std::FILE *file, const ProgramHeader &segment)
{
	char start[16];
	return segment.type == PT_NOTE && segment.file_size >= sizeof(start) && read_at(file, segment.offset, start, sizeof(start))
		&& std::memcmp(start + 12, "QOS", 4) == 0;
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

std::expected<Program, std::string_view> open(const char *path)
{
	using namespace std::literals;
	Program program{.file{std::fopen(path, "rb")}, .entry = 0, .headers_offset = 0, .headers = {}, .is_qos = false};
	if (program.file == nullptr) {
		return std::unexpected{"can't be opened"sv};
	}
	detail::Header header;
	if (!detail::read_at(program.file.get(), 0, &header, sizeof(header))
		|| std::memcmp(header.ident, "\x7f" "ELF\1\1", 6) != 0 || header.machine != detail::MACHINE_386
		|| header.program_header_size != sizeof(ProgramHeader) || header.program_header_count > detail::MAX_PROGRAM_HEADERS) {
		return std::unexpected{"not a 32-bit x86 program"sv};
	}
	program.entry = header.entry;
	program.headers_offset = header.program_headers;
	program.headers.resize(header.program_header_count);
	if (!detail::read_at(program.file.get(), header.program_headers, program.headers.data(),
		    static_cast<std::uint32_t>(program.headers.size() * sizeof(ProgramHeader)))) {
		return std::unexpected{"can't be read"sv};
	}
	for (const auto &segment : program.headers) {
		program.is_qos = program.is_qos || detail::is_qos_note(program.file.get(), segment);
	}
	if (program.is_qos) {
		return program;
	}
	if (header.type != detail::TYPE_EXEC) {
		return std::unexpected{"position-independent: not supported yet"sv};
	}
	for (const auto &segment : program.headers) {
		if (segment.type == detail::PT_INTERP) {
			return std::unexpected{"needs shared libraries: not supported yet"sv};
		}
		if (segment.type == detail::PT_LOAD && (segment.file_size > segment.memory_size
			    || segment.address + segment.memory_size < segment.address
			    || segment.address + segment.memory_size > detail::PAGES_END)) {
			return std::unexpected{"no room for it at its addresses"sv};
		}
	}
	return program;
}

std::expected<Image, std::string_view> place(Program &program)
{
	using namespace std::literals;
	if (!detail::clear()) {
		return std::unexpected{"the program before can't be cleared"sv};
	}
	const auto headers_size = static_cast<std::uint32_t>(program.headers.size() * sizeof(ProgramHeader));
	Image image{.entry = program.entry, .program_headers = 0,
		.program_header_count = static_cast<std::uint32_t>(program.headers.size())};
	for (const auto &segment : program.headers) {
		if (segment.type != detail::PT_LOAD || segment.memory_size == 0) {
			continue;
		}
		const auto start = detail::page_of(segment.address);
		if (!detail::make_room(start, detail::pages_of(segment))) {
			return std::unexpected{"no room for it at its addresses"sv};
		}
		if (!detail::read_at(program.file.get(), segment.offset, reinterpret_cast<void *>(segment.address), segment.file_size)) {
			return std::unexpected{"can't be read"sv};
		}
		if (!qos::runtime::protect_pages(start, detail::pages_of(segment), detail::protection_of(segment))) {
			return std::unexpected{"its pages can't be protected"sv};
		}
		if (detail::holds(segment, program.headers_offset, headers_size)) {
			image.program_headers = segment.address + (program.headers_offset - segment.offset);
		}
	}
	return image;
}

} // namespace linux_layer::elf_file
