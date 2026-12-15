// Whose program an ELF file is (see qos/kernel/program_identity.h)
#include "qos/kernel/program_identity.h"
#include "qos/abi/program_note.h"
#include "qos/abi/syscall.h"
#include "qos/kernel/program.h"
#include "qos/memory.h"

namespace qos::program::identity {

using namespace std::literals;

constexpr std::uint32_t IDENT_OS_ABI = 7;	// e_ident's index
constexpr std::uint8_t OS_ABI_GNU = 3;		// also called ELFOSABI_LINUX
constexpr std::uint32_t NOTE_GNU_ABI_TAG = 1;	// the note's type: 4 words, the system and its version
constexpr std::uint32_t GNU_ABI_LINUX = 0;	// its first word
constexpr std::uint32_t MAX_NOTES = 256;	// bytes of a note segment looked at: the notes in question are small
constexpr std::uint32_t MAX_LOADER_PATH = 128;

struct NoteHeader {
	std::uint32_t owner_size;
	std::uint32_t description_size;
	std::uint32_t type;
};

// The start of a segment as it is in the file, at most into.size() bytes:
// how many, 0 (and read_failed) if it can't be read
std::uint32_t read_start(const Files &files, const std::string_view path, const elf::ProgramHeader &segment,
	const std::span<char> into, bool &read_failed)
{
	const auto size = segment.filesz < into.size() ? segment.filesz : into.size();
	if (size != 0 && !files.read(path, segment.offset, into.first(size))) {
		read_failed = true;
		return 0;
	}
	return size;
}

// The word at offset of text, which holds it
std::uint32_t word_at(const std::string_view text, const std::uint32_t offset)
{
	std::uint32_t word;
	memcpy(&word, text.data() + offset, sizeof(word));
	return word;
}

// What the notes (one after the other, each part padded to 4 bytes) say
Identity of_notes(std::string_view notes)
{
	while (notes.size() >= sizeof(NoteHeader)) {
		NoteHeader note;
		memcpy(&note, notes.data(), sizeof(note));
		notes.remove_prefix(sizeof(note));
		const auto owner_room = (std::uint64_t{note.owner_size} + 3) & ~std::uint64_t{3};
		const auto room = owner_room + ((std::uint64_t{note.description_size} + 3) & ~std::uint64_t{3});
		if (room > notes.size()) {
			break;	// cut off
		}
		const auto owner = notes.substr(0, note.owner_size);
		const auto description = notes.substr(owner_room, note.description_size);
		if (owner == std::string_view{program_note::OWNER, sizeof(program_note::OWNER)}
			&& note.type == program_note::TYPE_PROGRAM && description.size() >= sizeof(std::uint32_t)) {
			return word_at(description, 0) == syscall::VERSION ? Identity::QOS : Identity::OTHER_SYSTEM_CALLS;
		}
		if (owner == "GNU\0"sv && note.type == NOTE_GNU_ABI_TAG && description.size() >= sizeof(std::uint32_t)
			&& word_at(description, 0) == GNU_ABI_LINUX) {
			return Identity::LINUX;
		}
		notes.remove_prefix(room);
	}
	return Identity::UNKNOWN;
}

bool is_linux_loader(const std::string_view path)
{
	return path.find("/ld-linux"sv) != path.npos || path.find("/ld-musl-"sv) != path.npos
		|| path.find("/ld-uClibc"sv) != path.npos;
}

} // namespace qos::program::identity

namespace qos::program {

QOS_CALL Identity identify(const Files &files, const std::string_view path, const elf::Header &header,
	const std::span<const elf::ProgramHeader> headers, bool &read_failed)
{
	auto result = header.ident[identity::IDENT_OS_ABI] == identity::OS_ABI_GNU ? Identity::LINUX : Identity::UNKNOWN;
	for (const auto &segment : headers) {
		if (segment.type == elf::PT_NOTE) {
			char notes[identity::MAX_NOTES];
			const auto size = identity::read_start(files, path, segment, notes, read_failed);
			const auto found = identity::of_notes({notes, size});
			if (found == Identity::QOS || found == Identity::OTHER_SYSTEM_CALLS) {
				return found;
			}
			result = found == Identity::UNKNOWN ? result : found;
		} else if (segment.type == elf::PT_INTERP) {
			char loader[identity::MAX_LOADER_PATH];
			const auto size = identity::read_start(files, path, segment, loader, read_failed);
			result = identity::is_linux_loader({loader, size}) ? Identity::LINUX : result;
		}
	}
	return result;
}

} // namespace qos::program
