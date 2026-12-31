// A SATA disk on an AHCI port (see ahci_port.h)
#include "ahci_port.h"
#include "command_history.h"
#include "qos/memory.h"
#include "qos/modules/memory.h"
#include "qos/modules/uptime.h"

#include <cstdint>
#include <cstring>

namespace qos::storage::ahci_port::detail {

constexpr std::uint32_t PAGE_SIZE = 4096;
constexpr std::uint32_t SECTOR_SIZE = logical_sectors::SECTOR;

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
	const std::uint32_t bytes, const bool is_write, const std::uint8_t features)
{
	ata::CommandRecord record{};
	record.lba = static_cast<std::uint32_t>(lba);
	record.count = static_cast<std::uint16_t>(count);
	record.command = command;
	if (!wait_until_clear(ahci::PxTFD, ahci::PxTFD_BSY | ahci::PxTFD_DRQ, detail::COMMAND_TIMEOUT_MS)) {
		record.result = ata::CommandResult::NOT_READY;
		record.data = is_write ? first_word(bytes) : 0;
		record_state(record);
		command_history::record(record);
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
	fis.features_low = features;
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
	written_header_ = header;
	written_prd_ = command_table_->prdt[0];
	memcpy(&written_fis_, &fis, sizeof(fis));

	write_register(ahci::PxIS, 0xFFFFFFFF);
	detail::barrier();
	record.issued_before = read_register(ahci::PxCI);
	write_register(ahci::PxCI, 1);	// slot 0

	const auto start = uptime::milliseconds();
	auto result = ata::CommandResult::DEVICE_ERROR;
	for (;;) {
		if ((read_register(ahci::PxIS) & ahci::PxIS_TFES) != 0) {
			break;	// the device reported an error
		}
		if ((read_register(ahci::PxCI) & 1) == 0) {
			detail::barrier();
			const bool done = (read_register(ahci::PxTFD) & ahci::PxTFD_ERR) == 0;
			record.result = done ? ata::CommandResult::DONE : ata::CommandResult::DEVICE_ERROR;
			record.data = first_word(bytes);
			record_state(record);
			command_history::record(record);
			return done;
		}
		if (uptime::milliseconds() - start >= detail::COMMAND_TIMEOUT_MS) {
			result = ata::CommandResult::TIMED_OUT;
			break;
		}
		asm volatile("pause");
	}
	record.result = result;
	record.data = first_word(bytes);
	record_state(record);
	command_history::record(record);
	// A failed or stuck command: restart the port so the next one can run
	// (6.2.2.1)
	if (stop_engine()) {
		start_engine();
	}
	return false;
}

std::uint32_t AhciPort::first_word(const std::uint32_t bytes) const
{
	return bytes >= 4 ? static_cast<std::uint32_t>(bounce_[0] | bounce_[1] << 8 | bounce_[2] << 16 | bounce_[3] << 24) : 0u;
}

// The port's registers, the command table and header as the controller
// left them, and the device's last Register FIS, into record
void AhciPort::record_state(ata::CommandRecord &record) const
{
	detail::barrier();
	record.task_file = read_register(ahci::PxTFD);
	record.interrupt_status = read_register(ahci::PxIS);
	record.sata_error = read_register(ahci::PxSERR);
	record.active = read_register(ahci::PxSACT);
	const auto &header = command_list_[0];
	record.bytes_transferred = header.bytes_transferred;
	ahci::RegisterFis table_fis;
	memcpy(&table_fis, command_table_->command_fis, sizeof(table_fis));
	record.table_command = table_fis.command;
	record.table_lba = static_cast<std::uint32_t>(table_fis.lba0 | table_fis.lba1 << 8 | table_fis.lba2 << 16)
		| static_cast<std::uint32_t>(table_fis.lba3) << 24;
	record.table_count = static_cast<std::uint16_t>(table_fis.count_low | table_fis.count_high << 8);
	const auto prd = command_table_->prdt[0];
	record.table_matches = static_cast<std::uint8_t>(
		(memcmp(&table_fis, &written_fis_, sizeof(table_fis)) == 0 ? ata::TABLE_FIS_SAME : 0)
		| (prd.address_low == written_prd_.address_low && prd.address_high == written_prd_.address_high
			&& prd.byte_count == written_prd_.byte_count ? ata::TABLE_PRDT_SAME : 0)
		| (header.flags == written_header_.flags && header.prdt_length == written_header_.prdt_length
			&& header.table_low == written_header_.table_low && header.table_high == written_header_.table_high
			? ata::TABLE_HEADER_SAME : 0));
	const auto *received = reinterpret_cast<const std::uint8_t *>(command_list_) + detail::FIS_RECEIVE_OFFSET
		+ ahci::RECEIVED_REGISTER_FIS;
	record.device_status = received[2];
	record.device_error = received[3];
	record.device_lba = static_cast<std::uint32_t>(received[4] | received[5] << 8 | received[6] << 16)
		| static_cast<std::uint32_t>(received[8]) << 24;
	record.device_count = static_cast<std::uint16_t>(received[12] | received[13] << 8);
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
	const auto block_bytes = logical_sectors::size_in(word(106), word(117), word(118));
	if (!logical_sectors::is_usable(block_bytes, BOUNCE_SIZE)) {
		return false;
	}
	block_sectors_ = static_cast<std::uint32_t>(block_bytes / detail::SECTOR_SIZE);
	// Words 100-103: the LBA48 count of its own sectors
	sectors_ = word(100) | static_cast<std::uint64_t>(word(101)) << 16 | static_cast<std::uint64_t>(word(102)) << 32
		| static_cast<std::uint64_t>(word(103)) << 48;
	sectors_ *= block_sectors_;
	return sectors_ != 0;
}

std::uint64_t AhciPort::sectors() const
{
	return sectors_;
}

std::string_view AhciPort::model() const
{
	return {model_, model_length_};
}

std::uint32_t AhciPort::block_sectors() const
{
	return block_sectors_;
}

std::span<std::uint8_t> AhciPort::buffer()
{
	return {bounce_, BOUNCE_SIZE};
}

bool AhciPort::read_blocks(const std::uint64_t block, const std::uint32_t blocks)
{
	return run(ahci::ATA_READ_DMA_EXT, block, blocks, blocks * block_sectors_ * detail::SECTOR_SIZE, false);
}

bool AhciPort::write_blocks(const std::uint64_t block, const std::uint32_t blocks)
{
	return run(ahci::ATA_WRITE_DMA_EXT, block, blocks, blocks * block_sectors_ * detail::SECTOR_SIZE, true);
}

bool AhciPort::read(const std::uint64_t lba, const std::uint32_t count, void *buffer)
{
	return logical_sectors::read(*this, block_sectors_, lba, count, static_cast<std::uint8_t *>(buffer));
}

bool AhciPort::write(const std::uint64_t lba, const std::uint32_t count, const void *buffer)
{
	return logical_sectors::write(*this, block_sectors_, lba, count, static_cast<const std::uint8_t *>(buffer));
}

bool AhciPort::flush()
{
	return run(ahci::ATA_FLUSH_CACHE_EXT, 0, 0, 0, false);
}

std::uint32_t AhciPort::report(const ata::Report kind, const std::span<std::uint8_t, ata::REPORT_SIZE> out)
{
	// one sector of data in (SMART's reads count it as 1, IDENTIFY as 0)
	const auto with_data = [&](const std::uint8_t command, const std::uint64_t lba, const std::uint32_t count,
		const std::uint8_t features) {
		if (!run(command, lba, count, detail::SECTOR_SIZE, false, features)) {
			return 0u;
		}
		memcpy(out.data(), bounce_, detail::SECTOR_SIZE);
		return detail::SECTOR_SIZE;
	};
	switch (kind) {
	case ata::Report::IDENTIFY:
		return with_data(ahci::ATA_IDENTIFY, 0, 0, 0);
	case ata::Report::SMART_DATA:
		return with_data(ahci::ATA_SMART, ahci::SMART_LBA, 1, ahci::SMART_READ_DATA);
	case ata::Report::SMART_THRESHOLDS:
		return with_data(ahci::ATA_SMART, ahci::SMART_LBA, 1, ahci::SMART_READ_THRESHOLDS);
	case ata::Report::SMART_STATUS: {
		if (!run(ahci::ATA_SMART, ahci::SMART_LBA, 0, 0, false, ahci::SMART_RETURN_STATUS)) {
			return 0;
		}
		detail::barrier();
		const auto *received = reinterpret_cast<const std::uint8_t *>(command_list_) + detail::FIS_RECEIVE_OFFSET
			+ ahci::RECEIVED_REGISTER_FIS;
		const bool is_exceeded = received[5] == ahci::SMART_EXCEEDED_MIDDLE && received[6] == ahci::SMART_EXCEEDED_HIGH;
		out[0] = is_exceeded ? ata::SMART_EXCEEDED : ata::SMART_PASSED;
		return 1;
	}
	case ata::Report::NVME_HEALTH:
		break;
	}
	return 0;
}

SpinLock &AhciPort::command_lock()
{
	return lock_;
}

} // namespace qos::storage
