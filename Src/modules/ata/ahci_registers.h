#pragma once
// AHCI (Serial ATA Advanced Host Controller Interface, revision 1.3.1):
// the registers and in-memory structures the module ata uses. Section
// numbers refer to that specification.
//
// The controller's registers are memory-mapped at its ABAR (PCI BAR 5):
// the generic host control registers first, then 0x80 bytes per port from
// 0x100. A port works from three structures in memory that the driver
// gives it by physical address: a command list (32 command headers), a
// receive area for what the device sends back (FISes), and per command a
// command table holding the command itself (a register FIS, the ATA
// registers as one packet) and the list of data buffers (PRDT).

#include <cstdint>

namespace qos::storage::ahci {

// PCI: class 01 (mass storage), subclass 06 (SATA), interface 01 (AHCI)
constexpr std::uint8_t PCI_CLASS = 0x01;
constexpr std::uint8_t PCI_SUBCLASS = 0x06;
constexpr std::uint8_t PCI_INTERFACE = 0x01;
constexpr std::uint32_t ABAR = 5;	// the BAR with the registers

// Generic host control (3.1)
constexpr std::uint32_t CAP = 0x00;	// capabilities
constexpr std::uint32_t GHC = 0x04;	// global host control
constexpr std::uint32_t PI = 0x0C;	// ports implemented: one bit per port
constexpr std::uint32_t VS = 0x10;	// version
constexpr std::uint32_t GHC_AE = 1u << 31;	// AHCI enable (else legacy mode, if it has one)
constexpr std::uint32_t GHC_IE = 1u << 1;	// interrupts: left off, the driver polls

constexpr std::uint32_t MAX_PORTS = 32;
constexpr std::uint32_t PORTS_OFFSET = 0x100;
constexpr std::uint32_t PORT_SIZE = 0x80;

// Port registers, relative to the port's 0x80 bytes (3.3)
constexpr std::uint32_t PxCLB = 0x00;	// command list base (1KB-aligned), and PxCLBU the upper half
constexpr std::uint32_t PxCLBU = 0x04;
constexpr std::uint32_t PxFB = 0x08;	// FIS receive base (256-byte aligned), and PxFBU
constexpr std::uint32_t PxFBU = 0x0C;
constexpr std::uint32_t PxIS = 0x10;	// interrupt status (write 1 to clear)
constexpr std::uint32_t PxIE = 0x14;	// interrupt enable
constexpr std::uint32_t PxCMD = 0x18;	// command and status
constexpr std::uint32_t PxTFD = 0x20;	// task file data: the device's status and error
constexpr std::uint32_t PxSIG = 0x24;	// signature: what kind of device answered
constexpr std::uint32_t PxSSTS = 0x28;	// SATA status: is a device there
constexpr std::uint32_t PxSERR = 0x30;	// SATA error (write 1 to clear)
constexpr std::uint32_t PxSACT = 0x34;	// SATA active (native command queuing): unused, 0 expected
constexpr std::uint32_t PxCI = 0x38;	// commands issued: one bit per slot, cleared when done

constexpr std::uint32_t PxCMD_ST = 1u << 0;	// start: process the command list
constexpr std::uint32_t PxCMD_FRE = 1u << 4;	// FIS receive enable
constexpr std::uint32_t PxCMD_FR = 1u << 14;	// FIS receive running
constexpr std::uint32_t PxCMD_CR = 1u << 15;	// command list running

constexpr std::uint32_t PxIS_TFES = 1u << 30;	// task file error: the command failed

constexpr std::uint32_t PxTFD_ERR = 1u << 0;
constexpr std::uint32_t PxTFD_DRQ = 1u << 3;
constexpr std::uint32_t PxTFD_BSY = 1u << 7;

constexpr std::uint32_t PxSSTS_DET = 0xF;	// device detection
constexpr std::uint32_t DET_PRESENT = 3;	// a device, and communication established

constexpr std::uint32_t SIGNATURE_ATA = 0x00000101;	// a disk (ATAPI, port multipliers, ... differ)

// ATA commands (ACS-3), 48-bit LBA
constexpr std::uint8_t ATA_IDENTIFY = 0xEC;
constexpr std::uint8_t ATA_READ_DMA_EXT = 0x25;
constexpr std::uint8_t ATA_WRITE_DMA_EXT = 0x35;
constexpr std::uint8_t ATA_FLUSH_CACHE_EXT = 0xEA;
constexpr std::uint8_t DEVICE_LBA = 1u << 6;	// the device register: LBA addressing

// SMART (ACS-3 7.48): command 0xB0, the operation in the features
// register, the LBA's middle and high bytes 0x4F and 0xC2 as a key
constexpr std::uint8_t ATA_SMART = 0xB0;
constexpr std::uint8_t SMART_READ_DATA = 0xD0;
constexpr std::uint8_t SMART_READ_THRESHOLDS = 0xD1;
constexpr std::uint8_t SMART_RETURN_STATUS = 0xDA;
constexpr std::uint64_t SMART_LBA = 0xC24F00;
// RETURN STATUS answers in the LBA's middle and high bytes of the
// device's Register FIS: these if a threshold is exceeded (else 0x4F, 0xC2)
constexpr std::uint8_t SMART_EXCEEDED_MIDDLE = 0xF4;
constexpr std::uint8_t SMART_EXCEEDED_HIGH = 0x2C;

// A command header: one of the command list's 32 slots (4.2.2)
struct CommandHeader {
	std::uint16_t flags;	// bits 0-4: the command FIS's length in dwords; bit 6: write (to the device)
	std::uint16_t prdt_length;	// entries in the command table's PRDT
	std::uint32_t bytes_transferred;	// set by the controller
	std::uint32_t table_low;	// the command table (128-byte aligned)
	std::uint32_t table_high;
	std::uint32_t reserved[4];
};
static_assert(sizeof(CommandHeader) == 32);
constexpr std::uint16_t HEADER_WRITE = 1u << 6;
constexpr std::uint32_t COMMAND_LIST_SIZE = 32 * sizeof(CommandHeader);	// 1KB

// A register FIS from host to device (SATA 3.0, 10.3.4): the ATA registers
// of one command
struct RegisterFis {
	std::uint8_t type;	// FIS_REGISTER_H2D
	std::uint8_t flags;	// bit 7: this is a command (not a device control update)
	std::uint8_t command;
	std::uint8_t features_low;
	std::uint8_t lba0, lba1, lba2;
	std::uint8_t device;
	std::uint8_t lba3, lba4, lba5;
	std::uint8_t features_high;
	std::uint8_t count_low, count_high;
	std::uint8_t icc;
	std::uint8_t control;
	std::uint8_t reserved[4];
};
static_assert(sizeof(RegisterFis) == 20);
constexpr std::uint8_t FIS_REGISTER_H2D = 0x27;
constexpr std::uint8_t FIS_COMMAND = 1u << 7;

// One data buffer of a command (4.2.3.3): at most 4MB, an even byte count
struct PrdEntry {
	std::uint32_t address_low;
	std::uint32_t address_high;
	std::uint32_t reserved;
	std::uint32_t byte_count;	// bits 0-21: bytes - 1
};
static_assert(sizeof(PrdEntry) == 16);

// A command table (4.2.3) with one PRD entry
struct CommandTable {
	std::uint8_t command_fis[64];
	std::uint8_t atapi_command[16];
	std::uint8_t reserved[48];
	PrdEntry prdt[1];
};
static_assert(sizeof(CommandTable) == 0x90);

constexpr std::uint32_t FIS_RECEIVE_SIZE = 256;
constexpr std::uint32_t RECEIVED_REGISTER_FIS = 0x40;	// the device's last Register FIS (D2H) in the receive area (4.2.1)

} // namespace qos::storage::ahci
