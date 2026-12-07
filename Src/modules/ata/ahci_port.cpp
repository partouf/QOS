// A SATA disk on an AHCI port (see ahci_port.h)
#include "ahci_port.h"
#include "qos/memory.h"
#include "qos/modules/memory.h"
#include "qos/modules/uptime.h"

#include <cstdint>

namespace qos::storage::ahci_port::detail {

constexpr std::uint32_t PAGE_SIZE = 4096;
constexpr std::uint32_t SECTOR_SIZE = 512;
constexpr std::uint32_t MAX_SECTORS_PER_COMMAND = AhciPort::BOUNCE_SIZE / SECTOR_SIZE;

// Where the port's structures lie in its DMA page: the command list
// (1KB-aligned), the FIS receive area (256-byte aligned), the command
// table (128-byte aligned)
constexpr std::uint32_t COMMAND_LIST_OFFSET = 0;
constexpr std::uint32_t FIS_RECEIVE_OFFSET = ahci::COMMAND_LIST_SIZE;
constexpr std::uint32_t COMMAND_TABLE_OFFSET = FIS_RECEIVE_OFFSET + ahci::FIS_RECEIVE_SIZE;
static_assert(COMMAND_TABLE_OFFSET % 128 == 0 && COMMAND_TABLE_OFFSET + sizeof(ahci::CommandTable) <= PAGE_SIZE);

constexpr std::uint32_t ENGINE_TIMEOUT_MS = 500;	// the spec allows the engine 500 ms to stop
constexpr std::uint32_t COMMAND_TIMEOUT_MS = 10000;	// a disk may first have to spin up

// The structures are plain memory the controller reads and writes: the
// compiler must finish writing them before a register write starts a
// command, and read them anew afterwards (x86 keeps the stores in order)
void barrier()
{
	asm volatile("" : : : "memory");
}

} // namespace qos::storage::ahci_port::detail

namespace qos::storage {

namespace detail = ahci_port::detail;

std::uint32_t AhciPort::read_register(const std::uint32_t offset) const
{
	return *reinterpret_cast<volatile const std::uint32_t *>(registers_ + offset);
}

void AhciPort::write_register(const std::uint32_t offset, const std::uint32_t value)
{
	*reinterpret_cast<volatile std::uint32_t *>(registers_ + offset) = value;
}

bool AhciPort::wait_until_clear(const std::uint32_t offset, const std::uint32_t bits, const std::uint32_t timeout_ms) const
{
	const auto start = uptime::milliseconds();
	while ((read_register(offset) & bits) != 0) {
		if (uptime::milliseconds() - start >= timeout_ms) {
			return false;
		}
		asm volatile("pause");
	}
	return true;
}

bool AhciPort::has_disk(const std::uintptr_t registers)
{
	const auto status = *reinterpret_cast<volatile const std::uint32_t *>(registers + ahci::PxSSTS);
	const auto signature = *reinterpret_cast<volatile const std::uint32_t *>(registers + ahci::PxSIG);
	return (status & ahci::PxSSTS_DET) == ahci::DET_PRESENT && signature == ahci::SIGNATURE_ATA;
}

// The port stops processing commands and receiving FISes (10.1.2)
bool AhciPort::stop_engine()
{
	write_register(ahci::PxCMD, read_register(ahci::PxCMD) & ~ahci::PxCMD_ST);
	if (!wait_until_clear(ahci::PxCMD, ahci::PxCMD_CR, detail::ENGINE_TIMEOUT_MS)) {
		return false;
	}
	write_register(ahci::PxCMD, read_register(ahci::PxCMD) & ~ahci::PxCMD_FRE);
	return wait_until_clear(ahci::PxCMD, ahci::PxCMD_FR, detail::ENGINE_TIMEOUT_MS);
}

// Errors cleared, then receiving and processing on again
void AhciPort::start_engine()
{
	write_register(ahci::PxSERR, 0xFFFFFFFF);
	write_register(ahci::PxIS, 0xFFFFFFFF);
	write_register(ahci::PxCMD, read_register(ahci::PxCMD) | ahci::PxCMD_FRE);
	write_register(ahci::PxCMD, read_register(ahci::PxCMD) | ahci::PxCMD_ST);
}

bool AhciPort::start()
{
	const auto page = memory::allocate_dma(detail::PAGE_SIZE);
	const auto bounce = memory::allocate_dma(BOUNCE_SIZE);
	if (page == 0 || bounce == 0 || !stop_engine()) {
		return false;
	}
	command_list_ = reinterpret_cast<ahci::CommandHeader *>(page + detail::COMMAND_LIST_OFFSET);
	command_table_ = reinterpret_cast<ahci::CommandTable *>(page + detail::COMMAND_TABLE_OFFSET);
	bounce_ = reinterpret_cast<std::uint8_t *>(bounce);

	const auto physical = memory::physical(page);
	write_register(ahci::PxCLB, physical + detail::COMMAND_LIST_OFFSET);
	write_register(ahci::PxCLBU, 0);
	write_register(ahci::PxFB, physical + detail::FIS_RECEIVE_OFFSET);
	write_register(ahci::PxFBU, 0);
	write_register(ahci::PxIE, 0);	// polled
	start_engine();
	return identify();
}

bool AhciPort::run(const std::uint8_t command, const std::uint64_t lba, const std::uint32_t count,
	const std::uint32_t bytes, const bool is_write)
{
	if (!wait_until_clear(ahci::PxTFD, ahci::PxTFD_BSY | ahci::PxTFD_DRQ, detail::COMMAND_TIMEOUT_MS)) {
		return false;
	}

	auto &header = command_list_[0];
	header = {};
	header.flags = static_cast<std::uint16_t>(sizeof(ahci::RegisterFis) / 4 | (is_write ? ahci::HEADER_WRITE : 0));
	header.prdt_length = bytes != 0 ? 1 : 0;
	header.table_low = memory::physical(reinterpret_cast<std::uintptr_t>(command_table_));

	*command_table_ = {};
	ahci::RegisterFis fis{};
	fis.type = ahci::FIS_REGISTER_H2D;
	fis.flags = ahci::FIS_COMMAND;
	fis.command = command;
	fis.device = ahci::DEVICE_LBA;
	fis.lba0 = static_cast<std::uint8_t>(lba);
	fis.lba1 = static_cast<std::uint8_t>(lba >> 8);
	fis.lba2 = static_cast<std::uint8_t>(lba >> 16);
	fis.lba3 = static_cast<std::uint8_t>(lba >> 24);
	fis.lba4 = static_cast<std::uint8_t>(lba >> 32);
	fis.lba5 = static_cast<std::uint8_t>(lba >> 40);
	fis.count_low = static_cast<std::uint8_t>(count);
	fis.count_high = static_cast<std::uint8_t>(count >> 8);
	memcpy(command_table_->command_fis, &fis, sizeof(fis));
	if (bytes != 0) {
		command_table_->prdt[0].address_low = memory::physical(reinterpret_cast<std::uintptr_t>(bounce_));
		command_table_->prdt[0].byte_count = bytes - 1;
	}

	write_register(ahci::PxIS, 0xFFFFFFFF);
	detail::barrier();
	write_register(ahci::PxCI, 1);	// slot 0

	const auto start = uptime::milliseconds();
	for (;;) {
		if ((read_register(ahci::PxIS) & ahci::PxIS_TFES) != 0) {
			break;	// the device reported an error
		}
		if ((read_register(ahci::PxCI) & 1) == 0) {
			detail::barrier();
			return (read_register(ahci::PxTFD) & ahci::PxTFD_ERR) == 0;
		}
		if (uptime::milliseconds() - start >= detail::COMMAND_TIMEOUT_MS) {
			break;
		}
		asm volatile("pause");
	}
	// A failed or stuck command: restart the port so the next one can run
	// (6.2.2.1)
	if (stop_engine()) {
		start_engine();
	}
	return false;
}

bool AhciPort::identify()
{
	if (!run(ahci::ATA_IDENTIFY, 0, 0, detail::SECTOR_SIZE, false)) {
		return false;
	}
	const auto word = [this](const std::uint32_t index) {
		return static_cast<std::uint16_t>(bounce_[2 * index] | bounce_[2 * index + 1] << 8);
	};

	// Words 27-46: the model, two characters per word, high byte first
	for (std::uint32_t i = 0; i < 20; ++i) {
		model_[2 * i] = static_cast<char>(word(27 + i) >> 8);
		model_[2 * i + 1] = static_cast<char>(word(27 + i));
	}
	model_length_ = sizeof(model_);
	while (model_length_ > 0 && (model_[model_length_ - 1] == ' ' || model_[model_length_ - 1] == '\0')) {
		--model_length_;
	}

	constexpr std::uint16_t LBA48_SUPPORTED = 1u << 10;	// word 83
	if ((word(83) & LBA48_SUPPORTED) == 0) {
		return false;
	}
	// Words 100-103: the LBA48 sector count; Drive counts in 32 bits (2TB)
	const std::uint64_t count = word(100) | static_cast<std::uint64_t>(word(101)) << 16
		| static_cast<std::uint64_t>(word(102)) << 32 | static_cast<std::uint64_t>(word(103)) << 48;
	sectors_ = count > 0xFFFFFFFFu ? 0xFFFFFFFFu : static_cast<std::uint32_t>(count);
	return sectors_ != 0;
}

std::uint32_t AhciPort::sectors() const
{
	return sectors_;
}

std::string_view AhciPort::model() const
{
	return {model_, model_length_};
}

bool AhciPort::read(std::uint32_t lba, std::uint32_t count, void *buffer)
{
	auto *out = static_cast<std::uint8_t *>(buffer);
	while (count > 0) {
		const auto chunk = count < detail::MAX_SECTORS_PER_COMMAND ? count : detail::MAX_SECTORS_PER_COMMAND;
		const auto bytes = chunk * detail::SECTOR_SIZE;
		if (!run(ahci::ATA_READ_DMA_EXT, lba, chunk, bytes, false)) {
			return false;
		}
		memcpy(out, bounce_, bytes);
		out += bytes;
		lba += chunk;
		count -= chunk;
	}
	return true;
}

bool AhciPort::write(std::uint32_t lba, std::uint32_t count, const void *buffer)
{
	const auto *in = static_cast<const std::uint8_t *>(buffer);
	while (count > 0) {
		const auto chunk = count < detail::MAX_SECTORS_PER_COMMAND ? count : detail::MAX_SECTORS_PER_COMMAND;
		const auto bytes = chunk * detail::SECTOR_SIZE;
		memcpy(bounce_, in, bytes);
		if (!run(ahci::ATA_WRITE_DMA_EXT, lba, chunk, bytes, true)) {
			return false;
		}
		in += bytes;
		lba += chunk;
		count -= chunk;
	}
	return true;
}

bool AhciPort::flush()
{
	return run(ahci::ATA_FLUSH_CACHE_EXT, 0, 0, 0, false);
}

SpinLock &AhciPort::command_lock()
{
	return lock_;
}

} // namespace qos::storage
