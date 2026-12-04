// BlockDevice through BIOS INT 13h (see qos/boot/bios_disk.h)
#include "qos/boot/bios_disk.h"
#include "qos/boot/bios.h"
#include "qos/memory.h"

#include <cstdint>

// Internal to this file
namespace qos::bios_disk::detail {

constexpr std::uint8_t INT_DISK = 0x13;
constexpr std::uint32_t AH_RESET = 0x00;
constexpr std::uint32_t AH_READ = 0x02;
constexpr std::uint32_t AH_PARAMETERS = 0x08;
constexpr std::uint32_t BLOCK_SIZE = 512;
constexpr std::uint32_t BOUNCE_BLOCKS = 18;	// one floppy track; longer reads are split
constexpr int ATTEMPTS = 3;

// In .bss: below 64KB, so the BIOS can address it as 0:offset, and it
// doesn't cross a 64KB boundary (which floppy DMA can't).
alignas(BLOCK_SIZE) std::uint8_t bounce[BOUNCE_BLOCKS * BLOCK_SIZE];

} // namespace qos::bios_disk::detail

using namespace qos::bios_disk::detail;

namespace qos {

bool BiosDisk::probe()
{
	bios::Regs regs{};
	regs.eax = AH_PARAMETERS << 8;
	regs.edx = drive_;
	bios_interrupt(INT_DISK, &regs);
	if (regs.carry()) {
		return false;
	}

	// CH = low 8 bits of the last cylinder, CL bits 6-7 = its bits 8-9,
	// CL bits 0-5 = sectors per track, DH = last head
	const auto ch = (regs.ecx >> 8) & 0xFF;
	const auto cl = regs.ecx & 0xFF;
	cylinders_ = (ch | ((cl & 0xC0) << 2)) + 1;
	sectors_ = cl & 0x3F;
	heads_ = ((regs.edx >> 8) & 0xFF) + 1;
	return sectors_ != 0;
}

bool BiosDisk::read(std::uint32_t lba, std::uint32_t count, void *buffer)
{
	if (sectors_ == 0) {
		return false;	// not probed
	}

	auto *out = static_cast<std::uint8_t *>(buffer);
	while (count > 0) {
		// up to the end of the track, and what fits in the bounce buffer
		std::uint32_t n = sectors_ - lba % sectors_;
		if (n > count) n = count;
		if (n > BOUNCE_BLOCKS) n = BOUNCE_BLOCKS;

		if (!read_chs(lba, static_cast<std::uint8_t>(n), bounce)) {
			return false;
		}
		memcpy(out, bounce, n * BLOCK_SIZE);

		lba += n;
		count -= n;
		out += n * BLOCK_SIZE;
	}
	return true;
}

bool BiosDisk::read_chs(const std::uint32_t lba, const std::uint8_t count, void *buffer)
{
	const auto sector = lba % sectors_ + 1;
	const auto head = (lba / sectors_) % heads_;
	const auto cylinder = lba / sectors_ / heads_;
	if (cylinder >= cylinders_) {
		return false;
	}

	for (int attempt = 0; attempt < ATTEMPTS; ++attempt) {
		bios::Regs regs{};
		regs.eax = (AH_READ << 8) | count;
		regs.ecx = ((cylinder & 0xFF) << 8) | ((cylinder >> 2) & 0xC0) | sector;
		regs.edx = (head << 8) | drive_;
		regs.ebx = reinterpret_cast<std::uintptr_t>(buffer);	// ES = 0
		bios_interrupt(INT_DISK, &regs);
		if (!regs.carry()) {
			return true;
		}

		bios::Regs reset{};
		reset.eax = AH_RESET << 8;
		reset.edx = drive_;
		bios_interrupt(INT_DISK, &reset);
	}
	return false;
}

} // namespace qos
