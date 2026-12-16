#pragma once
// The card's registers: 32 bits each, by their byte offset in BAR 2. The
// numbers are Linux's (drivers/gpu/drm/radeon: evergreend.h).

#include <cstdint>

namespace radeon::registers {

constexpr std::uint32_t BAR = 2;
constexpr std::uint32_t MEMORY_BAR = 0;		// the card's memory, as far as it is visible

constexpr std::uint32_t MEMORY_LOCATION = 0x2024;	// MC_VM_FB_LOCATION: where the GPU sees its memory, in 16MB: first (bits 0-15), last (16-31)
constexpr std::uint32_t MEMORY_SIZE = 0x5428;		// CONFIG_MEMSIZE: in bytes on these, in MB on cards with their own memory
constexpr std::uint32_t FLUSH_WRITES = 0x5480;		// HDP_MEM_COHERENCY_FLUSH_CNTL: 1 sends the processor's writes on to the memory

// The system aperture: the addresses that are the card's memory as they are,
// without page tables; in 4KB pages
constexpr std::uint32_t APERTURE_FIRST = 0x2034;	// MC_VM_SYSTEM_APERTURE_LOW_ADDR
constexpr std::uint32_t APERTURE_LAST = 0x2038;		// MC_VM_SYSTEM_APERTURE_HIGH_ADDR
constexpr std::uint32_t APERTURE_DEFAULT = 0x203C;	// MC_VM_SYSTEM_APERTURE_DEFAULT_ADDR: where an address that is none of them goes

constexpr std::uint32_t GRAPHICS_STATUS = 0x8010;	// GRBM_STATUS
constexpr std::uint32_t SYSTEM_STATUS = 0x0E50;		// SRBM_STATUS

// The copy engine ("async DMA")
namespace copy {
constexpr std::uint32_t RING_CONTROL = 0xD000;		// DMA_RB_CNTL
constexpr std::uint32_t RING_ENABLE = 1u << 0;
constexpr std::uint32_t RING_SIZE_SHIFT = 1;		// log2 of its words
constexpr std::uint32_t RING_BASE = 0xD004;		// DMA_RB_BASE: the address >> 8
constexpr std::uint32_t READ_POINTER = 0xD008;		// both in bytes from the ring's start
constexpr std::uint32_t WRITE_POINTER = 0xD00C;
constexpr std::uint32_t CONTROL = 0xD02C;		// DMA_CNTL
constexpr std::uint32_t CONTEXT_EMPTY_INTERRUPT = 1u << 28;
constexpr std::uint32_t STATUS = 0xD034;		// DMA_STATUS_REG
constexpr std::uint32_t IDLE = 1u << 0;
constexpr std::uint32_t SEMAPHORE_INCOMPLETE_TIMER = 0xD044;
constexpr std::uint32_t SEMAPHORE_FAIL_TIMER = 0xD048;
constexpr std::uint32_t MODE = 0xD0BC;			// DMA_MODE: 1 on these
} // namespace copy

// The first display controller: which picture it shows
namespace display {
constexpr std::uint32_t VGA_CONTROL = 0x330;		// D1VGA_CONTROL: bit 0 shows what the VGA part draws (text) instead of the picture
constexpr std::uint32_t VGA_SHOWN = 1u << 0;
constexpr std::uint32_t PICTURE_ENABLE = 0x6800;	// GRPH_ENABLE
constexpr std::uint32_t PICTURE_CONTROL = 0x6804;	// GRPH_CONTROL
constexpr std::uint32_t DEPTH_BITS = 3u << 0;
constexpr std::uint32_t DEPTH_32 = 2u << 0;
constexpr std::uint32_t FORMAT_BITS = 7u << 8;		// 0: alpha, red, green, blue, 8 bits each
constexpr std::uint32_t LAYOUT_BITS = 7u << 20;
constexpr std::uint32_t LAYOUT_ROWS = 1u << 20;		// one row of pixels after the other
constexpr std::uint32_t PICTURE_ADDRESS = 0x6810;	// GRPH_PRIMARY_SURFACE_ADDRESS: bits 8-31; the new one counts from the next frame on
constexpr std::uint32_t PICTURE_ADDRESS_HIGH = 0x681C;
constexpr std::uint32_t PITCH = 0x6818;			// from one row to the next, in pixels
constexpr std::uint32_t WIDTH = 0x6834;			// GRPH_X_END, GRPH_Y_END
constexpr std::uint32_t HEIGHT = 0x6838;
constexpr std::uint32_t UPDATE = 0x6844;		// GRPH_UPDATE
constexpr std::uint32_t UPDATE_PENDING = 1u << 2;	// the new address isn't shown yet
constexpr std::uint32_t COLUMNS_TOTAL = 0x6E00;		// CRTC_H_TOTAL: of the signal, with what isn't shown, less one
constexpr std::uint32_t ROWS_TOTAL = 0x6E1C;		// CRTC_V_TOTAL
constexpr std::uint32_t CONTROLLER = 0x6E70;		// CRTC_CONTROL
constexpr std::uint32_t CONTROLLER_ENABLE = 1u << 0;
} // namespace display

// A digital output (at CONTROL plus each of OFFSETS): the picture of a
// display controller on its way to a cable. What HDMI sends with it, packets
// between the pictures' rows, is here too.
namespace output {
constexpr std::uint32_t OFFSETS[] = {0x0000, 0x0C00, 0x9800, 0xA400, 0xB000, 0xBC00};
constexpr std::uint32_t CONTROL = 0x7000;
constexpr std::uint32_t CONTROL_SOURCE = 7u << 0;	// which display controller
constexpr std::uint32_t CONTROL_MODE_SHIFT = 12;	// as the card's own BIOS sets it (its table DIGxEncoderControl)
constexpr std::uint32_t CONTROL_MODE = 7u << CONTROL_MODE_SHIFT;
constexpr std::uint32_t MODE_DVI = 2;
constexpr std::uint32_t MODE_HDMI = 3;
constexpr std::uint32_t CONTROL_ON = 1u << 24;
constexpr std::uint32_t IS_DVI = 0x720C;		// 1 for DVI, 0 for HDMI (from that table too)
constexpr std::uint32_t SOUND_PACKETS = 0x7038;		// HDMI_AUDIO_PACKET_CONTROL
constexpr std::uint32_t CLOCK_PACKETS = 0x703C;		// HDMI_ACR_PACKET_CONTROL
constexpr std::uint32_t GENERAL_PACKETS = 0x7040;	// HDMI_VBI_PACKET_CONTROL
constexpr std::uint32_t INFO_PACKETS = 0x7044;		// HDMI_INFOFRAME_CONTROL0
constexpr std::uint32_t INFO_ROWS = 0x7048;		// HDMI_INFOFRAME_CONTROL1
constexpr std::uint32_t MUTE = 0x7058;			// HDMI_GC
constexpr std::uint32_t SOUND_CHANNELS = 0x705C;	// AFMT_AUDIO_PACKET_CONTROL2
constexpr std::uint32_t PICTURE_INFO = 0x7084;		// AFMT_AVI_INFO0 to 3
constexpr std::uint32_t CLOCK_32 = 0x70DC;		// HDMI_ACR_32_0, _1: cycles, then samples
constexpr std::uint32_t CLOCK_44 = 0x70E4;
constexpr std::uint32_t CLOCK_48 = 0x70EC;
constexpr std::uint32_t CHANNEL_LEFT = 0x7104;		// AFMT_60958_0 to 2
constexpr std::uint32_t CHANNEL_RIGHT = 0x7108;
constexpr std::uint32_t CHANNELS_OTHER = 0x7120;
constexpr std::uint32_t SOUND_CONTROL = 0x712C;		// AFMT_AUDIO_PACKET_CONTROL
constexpr std::uint32_t SOUND_SEND = 1u << 0;
constexpr std::uint32_t INFO_UPDATE = 0x7134;		// AFMT_INFOFRAME_CONTROL0
} // namespace output

// The sound that the card's HD Audio controller brings
namespace sound {
constexpr std::uint32_t CLOCK_SOURCE = 0x05AC;		// DCCG_AUDIO_DTO_SOURCE: a display controller's
constexpr std::uint32_t CLOCK_PHASE = 0x05B0;		// DCCG_AUDIO_DTO0_PHASE over _MODULE: a share of that clock
constexpr std::uint32_t CLOCK_MODULE = 0x05B4;
constexpr std::uint32_t CLOCK_CONTROL = 0x05BC;
constexpr std::uint32_t ENABLE = 0x5E78;		// AZ_HOT_PLUG_CONTROL
constexpr std::uint32_t ENABLED = 1u << 31 | 0xFu << 24;	// it, and its four pins
constexpr std::uint32_t SPEAKERS = 0x5F78;		// AZ_F0_CODEC_PIN0_CONTROL_CHANNEL_SPEAKER
constexpr std::uint32_t FORMATS = 0x5F84;		// ..._AUDIO_DESCRIPTOR0: plain samples
} // namespace sound

constexpr std::uint32_t NO_DEVICE = 0xFFFFFFFF;		// what a device that isn't there answers

// No member initialiser: the table of cards is zero, in .bss
struct Registers {
	std::uintptr_t mapped;

	std::uint32_t read(std::uint32_t offset) const;
	void write(std::uint32_t offset, std::uint32_t value) const;
};

} // namespace radeon::registers
