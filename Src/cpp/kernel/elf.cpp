// The checks of an ELF header (see qos/kernel/elf.h)
#include "qos/kernel/elf.h"
#include "qos/memory.h"

#include <cstdint>

namespace qos::elf {

QOS_CALL bool is_for_other_processor(const Header &header)
{
	return memcmp(header.ident, MAGIC, sizeof(MAGIC)) == 0
		&& (header.ident[4] != CLASS_32 || header.ident[5] != DATA_LSB || header.machine != MACHINE_386);
}

QOS_CALL bool check_header(const Header &header, const std::uint32_t size, const std::uint16_t type)
{
	return size >= sizeof(Header)
		&& memcmp(header.ident, MAGIC, sizeof(MAGIC)) == 0
		&& header.ident[4] == CLASS_32 && header.ident[5] == DATA_LSB
		&& header.type == type && header.machine == MACHINE_386
		&& header.phentsize == sizeof(ProgramHeader)
		&& std::uint64_t{header.phoff} + std::uint64_t{header.phnum} * sizeof(ProgramHeader) <= size;
}

} // namespace qos::elf
