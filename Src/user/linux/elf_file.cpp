// A Linux program's file, loaded (elf_file.h)
#include "elf_file.h"
#include "files.h"
#include "memory.h"

#include "qos/runtime/pages.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace linux_layer::elf_file::detail {

using namespace std::literals;

constexpr std::uint16_t TYPE_EXEC = 2;
constexpr std::uint16_t TYPE_DYN = 3;
constexpr std::uint32_t MAX_INTERPRETER_PATH = 256;
#if defined(__x86_64__)
constexpr std::uint16_t MACHINE = 62;	// EM_X86_64
constexpr char CLASS = 2;	// ELFCLASS64
constexpr std::string_view NOT_FOR_THIS = "not a 64-bit x86 program";
#else
constexpr std::uint16_t MACHINE = 3;	// EM_386
constexpr char CLASS = 1;	// ELFCLASS32
constexpr std::string_view NOT_FOR_THIS = "not a 32-bit x86 program";
#endif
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
	std::uintptr_t entry;
	std::uintptr_t program_headers;	// file offset
	std::uintptr_t section_headers;
	std::uint32_t flags;
	std::uint16_t header_size;
	std::uint16_t program_header_size;
	std::uint16_t program_header_count;
	std::uint16_t section_header_size;
	std::uint16_t section_header_count;
	std::uint16_t section_names;
};
static_assert(sizeof(Header) == (sizeof(std::uintptr_t) == 8 ? 64 : 52));

bool read_at(const Program &program, const std::uintptr_t offset, void *into, const std::uintptr_t size)
{
	if (program.signature) {
		return program.signature->read(offset, {static_cast<char *>(into), size});
	}
	auto *const file = program.file.get();
	return std::fseek(file, static_cast<long>(offset), SEEK_SET) == 0 && std::fread(into, 1, size, file) == size;
}

constexpr std::uintptr_t page_of(const std::uintptr_t address) { return address & ~std::uintptr_t{qos::runtime::PAGE_SIZE - 1}; }
constexpr std::uintptr_t page_up(const std::uintptr_t address) { return page_of(address + qos::runtime::PAGE_SIZE - 1); }

// Whether a note segment is QOS's (its sizes and type before the owner)
bool is_qos_note(const Program &program, const ProgramHeader &segment)
{
	char start[16];
	return segment.type == PT_NOTE && segment.file_size >= sizeof(start) && read_at(program, segment.offset, start, sizeof(start))
		&& std::memcmp(start + 12, "QOS", 4) == 0;
}

qos::syscall::Protection protection_of(const ProgramHeader &segment)
{
	return (segment.flags & PF_X) != 0 ? qos::syscall::Protection::EXECUTABLE
		: (segment.flags & PF_W) != 0 ? qos::syscall::Protection::WRITABLE : qos::syscall::Protection::READ_ONLY;
}

bool holds(const ProgramHeader &segment, const std::uintptr_t offset, const std::uintptr_t size)
{
	return offset >= segment.offset && offset - segment.offset + size <= segment.file_size;
}

// The pages its PT_LOAD segments span: [first, end), as linked
struct Extent {
	std::uintptr_t first = ~std::uintptr_t{0};
	std::uintptr_t end = 0;
};
Extent extent_of(const Program &program)
{
	Extent extent;
	for (const auto &segment : program.headers) {
		if (segment.type == PT_LOAD && segment.memory_size != 0) {
			extent.first = std::min(extent.first, page_of(segment.address));
			extent.end = std::max(extent.end, page_up(segment.address + segment.memory_size));
		}
	}
	return extent;
}

// What placing an object gave: where it went (its addresses + base), its
// entry and where its program headers are in memory
struct Placed {
	std::uintptr_t base;
	std::uintptr_t entry;
	std::uintptr_t program_headers;
};

// The object's segments into pages: a static one's where it says, a
// position-independent one's where there is room; the pages it spans taken
// at once (gaps between segments too), each segment read in, then given
// its protection
std::expected<Placed, std::string_view> place_object(Program &program)
{
	using namespace std::literals;
	const auto extent = extent_of(program);
	if (extent.end <= extent.first) {
		return std::unexpected{"no segment to load"sv};
	}
	const auto count = static_cast<std::uint32_t>((extent.end - extent.first) / qos::runtime::PAGE_SIZE);
	std::uintptr_t base = 0;
	if (program.is_position_independent) {
		const auto start = memory::free_pages(count);
		if (start == 0) {
			return std::unexpected{"no room for it"sv};
		}
		base = start - extent.first;
	}
	if (!memory::take_pages(base + extent.first, count)) {
		return std::unexpected{"no room for it at its addresses"sv};
	}
	memory::note_not_anonymous(base + extent.first, extent.end - extent.first);
	const auto headers_size = program.headers.size() * sizeof(ProgramHeader);
	Placed placed{.base = base, .entry = base + program.entry, .program_headers = 0};
	for (const auto &segment : program.headers) {
		if (segment.type != PT_LOAD || segment.memory_size == 0) {
			continue;
		}
		if (!read_at(program, segment.offset, reinterpret_cast<void *>(base + segment.address), segment.file_size)) {
			return std::unexpected{"can't be read"sv};
		}
		if (holds(segment, program.headers_offset, headers_size)) {
			placed.program_headers = base + segment.address + (program.headers_offset - segment.offset);
		}
	}
	for (const auto &segment : program.headers) {
		if (segment.type == PT_LOAD && segment.memory_size != 0 && protection_of(segment) != qos::syscall::Protection::WRITABLE) {
			const auto start = page_of(base + segment.address);
			const auto pages = static_cast<std::uint32_t>((page_up(base + segment.address + segment.memory_size) - start)
				/ qos::runtime::PAGE_SIZE);
			if (!memory::set_rights(start, pages, protection_of(segment))) {
				return std::unexpected{"its pages can't be protected"sv};
			}
		}
	}
	return placed;
}

} // namespace linux_layer::elf_file::detail

namespace linux_layer::elf_file {

std::expected<Program, std::string_view> open(const char *path)
{
	using namespace std::literals;
	Program program{.file{std::fopen(path, "rb")}, .entry = 0, .headers_offset = 0, .headers = {}, .is_qos = false,
		.is_position_independent = false, .signature = {}, .interpreter = {}};
	if (program.file == nullptr) {
		return std::unexpected{"can't be opened"sv};
	}
	program.signature = signatures::SignedFile::open(fileno(program.file.get()));
	detail::Header header;
	if (!detail::read_at(program, 0, &header, sizeof(header))
		|| std::memcmp(header.ident, "\x7f" "ELF", 4) != 0 || header.ident[4] != detail::CLASS || header.ident[5] != 1
		|| header.machine != detail::MACHINE
		|| header.program_header_size != sizeof(ProgramHeader) || header.program_header_count > detail::MAX_PROGRAM_HEADERS) {
		return std::unexpected{detail::NOT_FOR_THIS};
	}
	program.entry = header.entry;
	program.headers_offset = header.program_headers;
	program.headers.resize(header.program_header_count);
	if (!detail::read_at(program, header.program_headers, program.headers.data(),
		    program.headers.size() * sizeof(ProgramHeader))) {
		return std::unexpected{"can't be read"sv};
	}
	for (const auto &segment : program.headers) {
		program.is_qos = program.is_qos || detail::is_qos_note(program, segment);
	}
	if (program.is_qos) {
		return program;
	}
	if (header.type != detail::TYPE_EXEC && header.type != detail::TYPE_DYN) {
		return std::unexpected{"not a program"sv};
	}
	program.is_position_independent = header.type == detail::TYPE_DYN;
	for (const auto &segment : program.headers) {
		if (segment.type == detail::PT_INTERP) {
			if (segment.file_size < 2 || segment.file_size > detail::MAX_INTERPRETER_PATH) {
				return std::unexpected{"its interpreter's path is no path"sv};
			}
			program.interpreter.resize(segment.file_size);
			if (!detail::read_at(program, segment.offset, program.interpreter.data(), segment.file_size)) {
				return std::unexpected{"can't be read"sv};
			}
			program.interpreter.resize(program.interpreter.find('\0'));	// it ends with one
		}
		// a position-independent one goes where there is room (place_object),
		// one at fixed addresses must have them in a range of pages it may map
		if (segment.type == detail::PT_LOAD && (segment.file_size > segment.memory_size
			    || segment.address + segment.memory_size < segment.address
			    || (!program.is_position_independent && !memory::is_page_area(segment.address, segment.memory_size)))) {
			return std::unexpected{"no room for it at its addresses"sv};
		}
	}
	return program;
}

bool may_write_code(const Program &program)
{
	return program.signature && program.signature->may_write_code();
}

std::expected<Image, std::string_view> place(Program &program)
{
	using namespace std::literals;
	memory::give_back_all();	// the program before's
	std::expected<Program, std::string_view> interpreter = std::unexpected{""sv};
	if (!program.interpreter.empty()) {
		interpreter = open(files::place_of(program.interpreter.c_str()).c_str());
		if (!interpreter) {
			return std::unexpected{"its interpreter can't be run"sv};
		}
		if (may_write_code(program) && !interpreter->signature) {
			return std::unexpected{"its interpreter isn't signed"sv};
		}
		if (interpreter->is_qos || !interpreter->is_position_independent || !interpreter->interpreter.empty()) {
			return std::unexpected{"its interpreter is no dynamic loader"sv};
		}
	}
	const auto placed = detail::place_object(program);
	if (!placed) {
		memory::give_back_all();
		return std::unexpected{placed.error()};
	}
	Image image{.entry = placed->entry, .program_entry = placed->entry, .program_headers = placed->program_headers,
		.program_header_count = static_cast<std::uint32_t>(program.headers.size()), .interpreter_base = 0};
	if (interpreter) {
		const auto loader = detail::place_object(*interpreter);
		if (!loader) {
			memory::give_back_all();
			return std::unexpected{loader.error()};
		}
		image.entry = loader->entry;
		image.interpreter_base = loader->base;
	}
	return image;
}

} // namespace linux_layer::elf_file
