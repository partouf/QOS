#pragma once
// The BCM5709/5716's registers and values the driver uses (Docs/Bce.md):
// offsets in BAR0 ("direct"), in the chip's internal space reached through
// the register window ("internal"), in the bootcode's shared memory
// ("shared", from its base), and in a connection's context.

#include <cstdint>

namespace bce::registers {

// PCI, also at these offsets in BAR0
constexpr std::uint16_t BROADCOM = 0x14E4;
constexpr std::uint32_t PCI_MISC_CONFIG = 0x68;
constexpr std::uint32_t MISC_CONFIG_MAILBOX_WORD_SWAP = 1u << 3;
constexpr std::uint32_t MISC_CONFIG_WINDOW_ENABLE = 1u << 7;
constexpr std::uint32_t WINDOW_ADDRESS = 0x78;
constexpr std::uint32_t WINDOW_DATA = 0x80;
constexpr std::uint32_t INTERRUPT_ACKNOWLEDGE = 0x84;
constexpr std::uint32_t INTERRUPT_INDEX_VALID = 1u << 16;	// the low half: the status block index seen, a later one interrupts
constexpr std::uint32_t INTERRUPT_MASKED = 1u << 18;
constexpr std::uint32_t ATTENTION_ACKNOWLEDGE_SET = 0x88;	// attention bits seen set
constexpr std::uint32_t ATTENTION_ACKNOWLEDGE_CLEAR = 0x8C;	// and clear
constexpr std::uint32_t SWAP_TEST = 0x418;
constexpr std::uint32_t SWAP_TEST_EXPECTED = 0x01020304;

// Misc block
constexpr std::uint32_t MISC_COMMAND = 0x800;
constexpr std::uint32_t MISC_COMMAND_SOFTWARE_RESET = 1u << 4;
constexpr std::uint32_t CHIP_ID = 0x808;
constexpr std::uint32_t CHIP_NUMBER_MASK = 0xFFFF0000;
constexpr std::uint32_t CHIP_NUMBER_5709 = 0x57090000;	// the 5716 reports it too
constexpr std::uint32_t CHIP_REVISION_MASK = 0x0000F000;	// 0 A, 0x1000 B, 0x2000 C
constexpr std::uint32_t CHIP_STEP_MASK = 0xFFFFFFF0;
constexpr std::uint32_t BLOCKS_ENABLE = 0x810;	// writing a bit turns that block on
constexpr std::uint32_t BLOCKS_DISABLE = 0x814;	// and off
constexpr std::uint32_t BLOCK_TX_DMA = 1u << 4;
constexpr std::uint32_t BLOCK_RV2P = 1u << 15;
constexpr std::uint32_t BLOCK_RX_DMA = 1u << 17;
constexpr std::uint32_t BLOCK_HOST_COALESCING = 1u << 19;
constexpr std::uint32_t BLOCK_CONTEXT = 1u << 21;
constexpr std::uint32_t BLOCK_DMA_ENGINE = 1u << 26;
constexpr std::uint32_t BLOCKS_ALL = 0x17FFFFFF;
constexpr std::uint32_t CORE_CONTROL = 0x8C8;
constexpr std::uint32_t CORE_CONTROL_DMA = 1u << 16;
constexpr std::uint32_t MEDIA = 0x8EC;
constexpr std::uint32_t MEDIA_BOND_MASK = 0xFF;
constexpr std::uint32_t MEDIA_BOND_COPPER = 3;
constexpr std::uint32_t MEDIA_BOND_SERDES = 12;
constexpr std::uint32_t MEDIA_STRAP_OVERRIDE = 1u << 25;
constexpr std::uint32_t MEDIA_OVERRIDE_SHIFT = 21;	// 3 bits
constexpr std::uint32_t MEDIA_STRAP_SHIFT = 8;	// 3 bits

// DMA
constexpr std::uint32_t DMA_CONFIG = 0xC08;
constexpr std::uint32_t DMA_CONFIG_LITTLE_ENDIAN_HOST = 1u << 0 | 1u << 1 | 1u << 5;	// data bytes and words, control words
constexpr std::uint32_t DMA_CONFIG_READ_CHANNELS = 5u << 12;
constexpr std::uint32_t DMA_CONFIG_WRITE_CHANNELS = 3u << 16;
constexpr std::uint32_t DMA_CONFIG_FIELD_20 = 2u << 20;
constexpr std::uint32_t DMA_CONFIG_CLOCK_COMPENSATION = 1u << 11;

// Context memory: on the 5709 cached in host memory, pages the chip finds
// through a table in registers
constexpr std::uint32_t CONTEXT_COMMAND = 0x1000;
constexpr std::uint32_t CONTEXT_COMMAND_ENABLED = 1u << 0;
constexpr std::uint32_t CONTEXT_COMMAND_INITIALISE = 1u << 13;
constexpr std::uint32_t CONTEXT_COMMAND_FIELD_12 = 1u << 12;
constexpr std::uint32_t CONTEXT_COMMAND_PAGE_SHIFT = 16;	// log2(page) - 8
constexpr std::uint32_t CONTEXT_WRITE_CONTROL = 0x101C;
constexpr std::uint32_t CONTEXT_WRITE_DATA = 0x1020;
constexpr std::uint32_t CONTEXT_WRITE_BUSY = 1u << 30;
constexpr std::uint32_t CONTEXT_PAGE_CONTROL = 0x10C8;
constexpr std::uint32_t CONTEXT_PAGE_LOW = 0x10CC;
constexpr std::uint32_t CONTEXT_PAGE_HIGH = 0x10D0;
constexpr std::uint32_t CONTEXT_PAGE_VALID = 1u << 0;
constexpr std::uint32_t CONTEXT_PAGE_BUSY = 1u << 30;

// The MAC (EMAC)
constexpr std::uint32_t MAC_MODE = 0x1400;
constexpr std::uint32_t MAC_MODE_HALF_DUPLEX = 1u << 1;
constexpr std::uint32_t MAC_MODE_PORT_MASK = 3u << 2;
constexpr std::uint32_t MAC_MODE_PORT_MII = 1u << 2;	// 100 Mb/s
constexpr std::uint32_t MAC_MODE_PORT_GMII = 2u << 2;	// 1000 Mb/s
constexpr std::uint32_t MAC_MODE_PORT_MII_10 = 3u << 2;	// 10 Mb/s
constexpr std::uint32_t MAC_MODE_LOOPBACK = 1u << 4;
constexpr std::uint32_t MAC_MODE_2500 = 1u << 5;
constexpr std::uint32_t MAC_MODE_FORCE_LINK = 1u << 11;
constexpr std::uint32_t MAC_ATTENTION_ENABLE = 0x1408;
constexpr std::uint32_t MAC_ATTENTION_LINK = 1u << 11;
constexpr std::uint32_t MAC_ADDRESS_HIGH = 0x1410;	// bytes 0-1
constexpr std::uint32_t MAC_ADDRESS_LOW = 0x1414;	// bytes 2-5
constexpr std::uint32_t MAC_BACKOFF_SEED = 0x1498;
constexpr std::uint32_t MAC_RECEIVE_LIMIT = 0x149C;	// the longest frame taken
constexpr std::uint32_t MDIO_COMMAND = 0x14AC;
constexpr std::uint32_t MDIO_DATA_MASK = 0xFFFF;
constexpr std::uint32_t MDIO_REGISTER_SHIFT = 16;
constexpr std::uint32_t MDIO_PHY_SHIFT = 21;
constexpr std::uint32_t MDIO_WRITE = 1u << 26;
constexpr std::uint32_t MDIO_READ = 2u << 26;
constexpr std::uint32_t MDIO_BUSY = 1u << 29;	// set to start, clears when done
constexpr std::uint32_t MDIO_NO_EXTENSION = 1u << 30;
constexpr std::uint32_t MDIO_MODE = 0x14B4;
constexpr std::uint32_t MDIO_MODE_AUTO_POLL = 1u << 4;
constexpr std::uint32_t MAC_SEND_MODE = 0x14BC;
constexpr std::uint32_t MAC_SEND_MODE_FLOW_CONTROL = 1u << 4;
constexpr std::uint32_t MAC_RECEIVE_MODE = 0x14C8;
constexpr std::uint32_t MAC_RECEIVE_MODE_FLOW_CONTROL = 1u << 2;
constexpr std::uint32_t MAC_RECEIVE_MODE_KEEP_VLAN_TAG = 1u << 10;
constexpr std::uint32_t MAC_RECEIVE_MODE_SORT = 1u << 12;
constexpr std::uint32_t MULTICAST_HASH = 0x14D0;	// 8 words
constexpr std::uint32_t MULTICAST_HASH_WORDS = 8;

// The receive filter (RPM)
constexpr std::uint32_t MANAGEMENT_FRAMES = 0x180C;
constexpr std::uint32_t MANAGEMENT_FRAMES_ENABLE = 1u << 31;
constexpr std::uint32_t RECEIVE_SORT = 0x1820;
constexpr std::uint32_t RECEIVE_SORT_OWN_ADDRESS = 1u << 0;
constexpr std::uint32_t RECEIVE_SORT_BROADCAST = 1u << 16;
constexpr std::uint32_t RECEIVE_SORT_MULTICAST_HASH = 1u << 18;
constexpr std::uint32_t RECEIVE_SORT_ENABLE = 1u << 31;

// The RV2P engine
constexpr std::uint32_t RV2P_COMMAND = 0x2800;
constexpr std::uint32_t RV2P_COMMAND_RESET_PROGRAM_1 = 1u << 16;
constexpr std::uint32_t RV2P_COMMAND_RESET_PROGRAM_2 = 1u << 17;
constexpr std::uint32_t RV2P_CONFIG = 0x2808;
constexpr std::uint32_t RV2P_CONFIG_PAGE_SHIFT = 24;	// log2(page) - 8; the stall bits clear
constexpr std::uint32_t RV2P_INSTRUCTION_HIGH = 0x2830;
constexpr std::uint32_t RV2P_INSTRUCTION_LOW = 0x2834;
constexpr std::uint32_t RV2P_PROGRAM_1_ADDRESS = 0x2838;
constexpr std::uint32_t RV2P_PROGRAM_2_ADDRESS = 0x283C;
constexpr std::uint32_t RV2P_ADDRESS_WRITE = 1u << 31;

// The mailbox queue (MQ)
constexpr std::uint32_t MQ_CONFIG = 0x3C08;
constexpr std::uint32_t MQ_CONFIG_HALT_DISABLE = 1u << 1;	// 5709 A1 only
constexpr std::uint32_t MQ_CONFIG_BIN_MODE = 1u << 2;
constexpr std::uint32_t MQ_CONFIG_BYPASS_BLOCK_MASK = 7u << 4;	// 0: 256 bytes
constexpr std::uint32_t MQ_BYPASS_WINDOW_START = 0x3C1C;
constexpr std::uint32_t MQ_WINDOW_END = 0x3C20;
constexpr std::uint32_t MQ_WINDOW = 0x10000 + 0x4000 * 0x100;	// past the mailboxes of 16K connections
constexpr std::uint32_t MQ_MAP_L2_5 = 0x3D34;
constexpr std::uint32_t MQ_MAP_L2_5_ARM = 3u << 26;

// The send BD reader (TBDR)
constexpr std::uint32_t TBDR_CONFIG = 0x5008;
constexpr std::uint32_t TBDR_CONFIG_PAGE_MASK = 0xFu << 24;
constexpr std::uint32_t TBDR_CONFIG_PAGE_SHIFT = 24;	// log2(page) - 8
constexpr std::uint32_t TBDR_CONFIG_FIELD_6 = 0x40;

// Host coalescing (HC): writes the status block
constexpr std::uint32_t HC_COMMAND = 0x6800;
constexpr std::uint32_t HC_COMMAND_COALESCE_NOW = 1u << 16;	// the status block written now, with an interrupt
constexpr std::uint32_t HC_COMMAND_COALESCE_QUIETLY = 1u << 17;	// without
constexpr std::uint32_t HC_COMMAND_CLEAR_STATISTICS = 1u << 21;
constexpr std::uint32_t HC_CONFIG = 0x6808;
constexpr std::uint32_t HC_CONFIG_COLLECT_STATISTICS = 1u << 0;
constexpr std::uint32_t HC_CONFIG_RECEIVE_TIMER = 1u << 1;
constexpr std::uint32_t HC_CONFIG_SEND_TIMER = 1u << 2;
constexpr std::uint32_t HC_CONFIG_ONE_SHOT = 1u << 17;	// an interrupt masks the next, until acknowledged
constexpr std::uint32_t HC_CONFIG_IN_INTERRUPT = 1u << 18;	// meanwhile the in-interrupt trips and ticks count
constexpr std::uint32_t HC_ATTENTION_ENABLE = 0x680C;
constexpr std::uint32_t HC_ATTENTION_LINK = 1u << 0;
constexpr std::uint32_t HC_STATUS_LOW = 0x6810;
constexpr std::uint32_t HC_STATUS_HIGH = 0x6814;
constexpr std::uint32_t HC_STATISTICS_LOW = 0x6818;
constexpr std::uint32_t HC_STATISTICS_HIGH = 0x681C;
constexpr std::uint32_t HC_SEND_TRIP = 0x6820;	// BDs done before an update: (in interrupt << 16) | normal
constexpr std::uint32_t HC_COMPLETION_TRIP = 0x6824;
constexpr std::uint32_t HC_RECEIVE_TRIP = 0x6828;
constexpr std::uint32_t HC_RECEIVE_TICKS = 0x682C;	// microseconds before an update, likewise
constexpr std::uint32_t HC_SEND_TICKS = 0x6830;
constexpr std::uint32_t HC_COM_TICKS = 0x6834;
constexpr std::uint32_t HC_COMMAND_TICKS = 0x6838;
constexpr std::uint32_t HC_STATISTICS_COLLECT_TICKS = 0x6840;
constexpr std::uint32_t HC_STATISTICS_TICKS = 0x6844;

// Mailboxes of the connections (CID): 256 bytes each from 0x10000
constexpr std::uint32_t MAILBOXES = 0x10000;
constexpr std::uint32_t MAILBOX_SHIFT = 8;
constexpr std::uint32_t MAILBOX_RECEIVE_PRODUCER = 0x04;	// 16 bits
constexpr std::uint32_t MAILBOX_RECEIVE_BYTES = 0x08;
constexpr std::uint32_t MAILBOX_SEND_PRODUCER = 0x88;	// 16 bits
constexpr std::uint32_t MAILBOX_SEND_BYTES = 0x90;
// The highest BAR0 offset the driver touches lies below this: only so much is mapped
constexpr std::uint32_t MAPPED_BYTES = 0x20000;

// Contexts: 128 bytes per connection
constexpr std::uint32_t CONTEXT_SHIFT = 7;
constexpr std::uint32_t RECEIVE_CONNECTION = 0;
constexpr std::uint32_t SEND_CONNECTION = 16;
constexpr std::uint32_t CONTEXT_BYTES = 0x2000;	// in host pages
constexpr std::uint32_t RECEIVE_CONTEXT_TYPE = 0x00;
constexpr std::uint32_t RECEIVE_CONTEXT_TYPE_BD_CHAIN = 1u << 28;
constexpr std::uint32_t RECEIVE_CONTEXT_TYPE_SIZE = 1u << 16;
constexpr std::uint32_t RECEIVE_CONTEXT_PREFETCH = 2u << 8;
constexpr std::uint32_t RECEIVE_CONTEXT_HIGH_WATER_SHIFT = 4;	// in 16 BDs, at most 15
constexpr std::uint32_t RECEIVE_CONTEXT_HIGH_WATER_UNIT = 16;
constexpr std::uint32_t RECEIVE_CONTEXT_CHAIN_HIGH = 0x10;
constexpr std::uint32_t RECEIVE_CONTEXT_CHAIN_LOW = 0x14;
constexpr std::uint32_t SEND_CONTEXT_TYPE = 0x80;
constexpr std::uint32_t SEND_CONTEXT_TYPE_L2 = 1u << 28 | (0xC0 / 0x20) << 16;
constexpr std::uint32_t SEND_CONTEXT_COMMAND = 0x240;
constexpr std::uint32_t SEND_CONTEXT_COMMAND_L2 = 8u << 16;
constexpr std::uint32_t SEND_CONTEXT_CHAIN_HIGH = 0x258;
constexpr std::uint32_t SEND_CONTEXT_CHAIN_LOW = 0x25C;

// Internal: the receive processor's match control
constexpr std::uint32_t RXP_MATCH_CONTROL = 0xE00D0;

// Internal: where the bootcode's shared memory is
constexpr std::uint32_t SHARED_SIGNATURE = 0x160000;
constexpr std::uint32_t SHARED_SIGNATURE_MASK = 0xFFFF0000;
constexpr std::uint32_t SHARED_SIGNATURE_VALUE = 0x53530000;
constexpr std::uint32_t SHARED_BASE_OF_FUNCTION_0 = 0x160004;	// then one word per PCI function
constexpr std::uint32_t SHARED_BASE_FIXED = 0x167C00;	// older bootcode, without the signature

// Shared memory (from its base)
constexpr std::uint32_t SHARED_RESET_SIGNATURE = 0x000;
constexpr std::uint32_t RESET_SIGNATURE_SOFT = 0x4841564B;
constexpr std::uint32_t SHARED_DRIVER_MAILBOX = 0x004;
constexpr std::uint32_t SHARED_BOOTCODE_MAILBOX = 0x008;
constexpr std::uint32_t SHARED_DRIVER_PULSE = 0x010;
constexpr std::uint32_t DRIVER_PULSE_SEQUENCE_MASK = 0x7FFF;
constexpr std::uint32_t SHARED_DEVICE_SIGNATURE = 0x020;
constexpr std::uint32_t DEVICE_SIGNATURE_MASK = 0xFFFFFF00;
constexpr std::uint32_t DEVICE_SIGNATURE_VALUE = 0x44564900;
constexpr std::uint32_t SHARED_BOOTCODE_VERSION = 0x04C;
constexpr std::uint32_t SHARED_MAC_HIGH = 0x050;	// bytes 0-1 in its low half
constexpr std::uint32_t SHARED_MAC_LOW = 0x054;	// bytes 2-5
constexpr std::uint32_t SHARED_PORT_FEATURES = 0x0D8;
constexpr std::uint32_t PORT_FEATURE_MANAGEMENT = 1u << 26;	// ASF/IPMI firmware enabled
constexpr std::uint32_t SHARED_CONDITION = 0x1C8;
constexpr std::uint32_t CONDITION_MANAGEMENT_MASK = 0xE000;	// 0 unknown, all set: none running
constexpr std::uint32_t CONDITION_DRIVER_PRESENT = 0x100;
constexpr std::uint32_t SHARED_DRIVER_CAPABILITIES = 0x364;
constexpr std::uint32_t SHARED_BOOTCODE_CAPABILITIES = 0x368;
constexpr std::uint32_t CAPABILITIES_SIGNATURE_MASK = 0xFFFF0000;
constexpr std::uint32_t BOOTCODE_CAPABILITIES_SIGNATURE = 0xAA550000;
constexpr std::uint32_t DRIVER_CAPABILITIES_SIGNATURE = 0x35450000;
constexpr std::uint32_t CAPABILITY_KEEP_VLAN = 0x08 | 0x10;	// the management firmware's and the bootcode's

// Messages to the bootcode (driver mailbox): code | step | sequence; it
// answers with the sequence in its mailbox
constexpr std::uint32_t MESSAGE_SEQUENCE_MASK = 0xFFFF;
constexpr std::uint32_t MESSAGE_STEP_MASK = 0x00FF0000;
constexpr std::uint32_t MESSAGE_CODE_MASK = 0xFF000000;
constexpr std::uint32_t MESSAGE_RESET = 0x01000000;
constexpr std::uint32_t MESSAGE_GAVE_UP = 0x05000000;
constexpr std::uint32_t STEP_BEFORE_RESET = 0x00010000;
constexpr std::uint32_t STEP_AFTER_RESET = 0x00020000;
constexpr std::uint32_t STEP_BEFORE_MAC = 0x00030000;
constexpr std::uint32_t BOOTCODE_ANSWER_TIMEOUT = 1000;	// milliseconds

// The on-chip processors: their registers (internal) from a base
constexpr std::uint32_t PROCESSOR_MODE = 0x00;
constexpr std::uint32_t PROCESSOR_MODE_HALT = 1u << 10;
constexpr std::uint32_t PROCESSOR_STATE = 0x04;
constexpr std::uint32_t PROCESSOR_STATE_CLEAR = 0xFFFFFF;
constexpr std::uint32_t PROCESSOR_PROGRAM_COUNTER = 0x1C;
constexpr std::uint32_t PROCESSOR_INSTRUCTION = 0x20;
constexpr std::uint32_t RXP_REGISTERS = 0xC5000;
constexpr std::uint32_t RXP_SCRATCHPAD = 0xE0000;
constexpr std::uint32_t TXP_REGISTERS = 0x45000;
constexpr std::uint32_t TXP_SCRATCHPAD = 0x60000;
constexpr std::uint32_t TPAT_REGISTERS = 0x85000;
constexpr std::uint32_t TPAT_SCRATCHPAD = 0xA0000;
constexpr std::uint32_t COM_REGISTERS = 0x105000;
constexpr std::uint32_t COM_SCRATCHPAD = 0x120000;
constexpr std::uint32_t CP_REGISTERS = 0x185000;
constexpr std::uint32_t CP_SCRATCHPAD = 0x1A0000;

// The PHY (IEEE 802.3 clause 22 registers), at MDIO address 1
constexpr std::uint32_t PHY_ADDRESS = 1;
constexpr std::uint32_t PHY_CONTROL = 0;
constexpr std::uint32_t PHY_CONTROL_RESTART_NEGOTIATION = 1u << 9;
constexpr std::uint32_t PHY_CONTROL_NEGOTIATION = 1u << 12;
constexpr std::uint32_t PHY_STATUS = 1;
constexpr std::uint32_t PHY_STATUS_LINK = 1u << 2;	// latched low: read twice
constexpr std::uint32_t PHY_IDENTIFIER_1 = 2;
constexpr std::uint32_t PHY_IDENTIFIER_2 = 3;
constexpr std::uint32_t PHY_ADVERTISED = 4;
constexpr std::uint32_t PHY_PARTNER = 5;
constexpr std::uint32_t PHY_ABILITY_SELECTOR_802_3 = 0x01;
constexpr std::uint32_t PHY_ABILITY_10_HALF = 1u << 5;
constexpr std::uint32_t PHY_ABILITY_10_FULL = 1u << 6;
constexpr std::uint32_t PHY_ABILITY_100_HALF = 1u << 7;
constexpr std::uint32_t PHY_ABILITY_100_FULL = 1u << 8;
constexpr std::uint32_t PHY_GIGABIT_CONTROL = 9;
constexpr std::uint32_t PHY_GIGABIT_ADVERTISE_HALF = 1u << 8;
constexpr std::uint32_t PHY_GIGABIT_ADVERTISE_FULL = 1u << 9;
constexpr std::uint32_t PHY_GIGABIT_STATUS = 10;
constexpr std::uint32_t PHY_GIGABIT_PARTNER_HALF = 1u << 10;
constexpr std::uint32_t PHY_GIGABIT_PARTNER_FULL = 1u << 11;

} // namespace bce::registers
