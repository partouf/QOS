// BlockDevice through BIOS INT 13h (see qos/boot/bios_disk.h)
#include "qos/boot/bios_disk.h"
#include "qos/boot/bios.h"
#include "qos/memory.h"

#include <cstdint>

// Internal to this file
namespace qos::bios::disk::detail {

constexpr std::uint8_t INT_DISK = 0x13;
constexpr std::uint32_t AH_RESET = 0x00;
constexpr std::uint32_t AH_READ = 0x02;
constexpr std::uint32_t AH_PARAMETERS = 0x08;
constexpr std::uint32_t AH_EXTENSIONS = 0x41;	// BX = 55AAh -> BX = AA55h, CX = what is there
constexpr std::uint32_t AH_EXTENDED_READ = 0x42;	// DS:SI = AddressPacket
constexpr std::uint32_t AH_EXTENDED_PARAMETERS = 0x48;	// DS:SI = DriveParameters
constexpr std::uint32_t EXTENSIONS_ASK = 0x55AA;
constexpr std::uint32_t EXTENSIONS_ANSWER = 0xAA55;
constexpr std::uint32_t EXTENSIONS_PACKETS = 1;	// CX bit 0: AH=42h-44h, 47h, 48h
constexpr std::uint32_t BLOCK_SIZE = 512;
constexpr std::uint32_t BOUNCE_BLOCKS = 18;	// one floppy track; longer reads are split
constexpr int ATTEMPTS = 3;

// What AH=42h reads: count blocks from lba to segment:offset
struct [[gnu::packed]] AddressPacket {
	std::uint8_t size;
	std::uint8_t reserved;
	std::uint16_t count;
	std::uint16_t offset;
	std::uint16_t segment;
	std::uint64_t lba;
};
static_assert(sizeof(AddressPacket) == 16);

// What AH=48h fills in (the first part, version 1.x)
struct [[gnu::packed]] DriveParameters {
	std::uint16_t size;	// set to sizeof before the call
	std::uint16_t flags;
	std::uint32_t cylinders;
	std::uint32_t heads;
	std::uint32_t sectors_per_track;
	std::uint64_t blocks;
	std::uint16_t block_size;
};
static_assert(sizeof(DriveParameters) == 26);

// In .bss: below 64KB, so the BIOS can address them as 0:offset, and the
// buffer doesn't cross a 64KB boundary (which floppy DMA can't).
alignas(BLOCK_SIZE) std::uint8_t bounce[BOUNCE_BLOCKS * BLOCK_SIZE];
AddressPacket packet;
DriveParameters parameters;

} // namespace qos::bios::disk::detail

using namespace qos::bios::disk::detail;

namespace qos::bios {

bool Disk::probe()
{
	bios::Regs regs{};
	regs.eax = AH_PARAMETERS << 8;
	regs.edx = drive_;
	bios_interrupt(INT_DISK, &regs);
	if (!regs.carry()) {
		// CH = low 8 bits of the last cylinder, CL bits 6-7 = its bits 8-9,
		// CL bits 0-5 = sectors per track, DH = last head
		const auto ch = (regs.ecx >> 8) & 0xFF;
		const auto cl = regs.ecx & 0xFF;
		cylinders_ = (ch | ((cl & 0xC0) << 2)) + 1;
		sectors_per_track_ = cl & 0x3F;
		heads_ = ((regs.edx >> 8) & 0xFF) + 1;
	}

	regs = bios::Regs{};
	regs.eax = AH_EXTENSIONS << 8;
	regs.ebx = EXTENSIONS_ASK;
	regs.edx = drive_;
	bios_interrupt(INT_DISK, &regs);
	if (!regs.carry() && (regs.ebx & 0xFFFF) == EXTENSIONS_ANSWER && (regs.ecx & EXTENSIONS_PACKETS) != 0) {
		parameters = DriveParameters{};
		parameters.size = sizeof(parameters);
		regs = bios::Regs{};
		regs.eax = AH_EXTENDED_PARAMETERS << 8;
		regs.edx = drive_;
		regs.esi = reinterpret_cast<std::uintptr_t>(&parameters);	// DS = 0
		bios_interrupt(INT_DISK, &regs);
		if (!regs.carry() && parameters.block_size == BLOCK_SIZE && parameters.blocks != 0) {
			has_lba_ = true;
			lba_blocks_ = parameters.blocks < 0xFFFFFFFF ? static_cast<std::uint32_t>(parameters.blocks) : 0xFFFFFFFF;
		}
	}
	return has_lba_ || sectors_per_track_ != 0;
}

std::uint32_t Disk::block_count() const
{
	return has_lba_ ? lba_blocks_ : cylinders_ * heads_ * sectors_per_track_;
}

bool Disk::read(std::uint32_t lba, std::uint32_t count, void *buffer)
{
	if (!has_lba_ && sectors_per_track_ == 0) {
		return false;	// not probed
	}

	auto *out = static_cast<std::uint8_t *>(buffer);
	while (count > 0) {
		// what fits in the bounce buffer; by CHS also only up to the end of the track
		std::uint32_t n = has_lba_ ? BOUNCE_BLOCKS : sectors_per_track_ - lba % sectors_per_track_;
		if (n > count) n = count;
		if (n > BOUNCE_BLOCKS) n = BOUNCE_BLOCKS;

		const bool done = has_lba_ ? read_lba(lba, static_cast<std::uint16_t>(n), bounce)
					   : read_chs(lba, static_cast<std::uint8_t>(n), bounce);
		if (!done) {
			return false;
		}
		memcpy(out, bounce, n * BLOCK_SIZE);

		lba += n;
		count -= n;
		out += n * BLOCK_SIZE;
	}
	return true;
}

bool Disk::read_chs(const std::uint32_t lba, const std::uint8_t count, void *buffer)
{
	const auto sector = lba % sectors_per_track_ + 1;
	const auto head = (lba / sectors_per_track_) % heads_;
	const auto cylinder = lba / sectors_per_track_ / heads_;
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
		reset();
	}
	return false;
}

bool Disk::read_lba(const std::uint32_t lba, const std::uint16_t count, void *buffer)
{
	for (int attempt = 0; attempt < ATTEMPTS; ++attempt) {
		packet = AddressPacket{sizeof(AddressPacket), 0, count,
			static_cast<std::uint16_t>(reinterpret_cast<std::uintptr_t>(buffer)), 0, lba};	// segment 0
		bios::Regs regs{};
		regs.eax = AH_EXTENDED_READ << 8;
		regs.edx = drive_;
		regs.esi = reinterpret_cast<std::uintptr_t>(&packet);	// DS = 0
		bios_interrupt(INT_DISK, &regs);
		if (!regs.carry()) {
			return true;
		}
		reset();
	}
	return false;
}

void Disk::reset()
{
	bios::Regs regs{};
	regs.eax = AH_RESET << 8;
	regs.edx = drive_;
	bios_interrupt(INT_DISK, &regs);
}

} // namespace qos::bios
