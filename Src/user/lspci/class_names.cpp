// What a PCI device is, by its class (see class_names.h)
#include "class_names.h"

using namespace std::literals;

namespace lspci::detail {

struct Kind {
	std::uint8_t class_code;
	std::uint8_t subclass;	// ANY: every subclass of the class
	std::uint8_t interface;	// ANY: every interface
	std::string_view name;
};

constexpr std::uint8_t ANY = 0xFF;

// Most specific first: the first match names the device
constexpr Kind KINDS[] = {
	{0x01, 0x00, ANY, "SCSI controller"},
	{0x01, 0x01, ANY, "IDE controller"},
	{0x01, 0x02, ANY, "floppy controller"},
	{0x01, 0x04, ANY, "RAID controller"},
	{0x01, 0x05, ANY, "ATA controller"},
	{0x01, 0x06, 0x01, "SATA controller (AHCI)"},
	{0x01, 0x06, ANY, "SATA controller"},
	{0x01, 0x07, ANY, "SAS controller"},
	{0x01, 0x08, 0x02, "NVMe controller"},
	{0x01, 0x08, ANY, "non-volatile memory controller"},
	{0x01, ANY, ANY, "mass storage controller"},
	{0x02, 0x00, ANY, "Ethernet controller"},
	{0x02, 0x80, ANY, "network controller"},
	{0x02, ANY, ANY, "network controller"},
	{0x03, 0x00, ANY, "VGA controller"},
	{0x03, ANY, ANY, "display controller"},
	{0x04, 0x01, ANY, "audio device"},
	{0x04, 0x03, ANY, "HD audio controller"},
	{0x04, ANY, ANY, "multimedia controller"},
	{0x05, ANY, ANY, "memory controller"},
	{0x06, 0x00, ANY, "host bridge"},
	{0x06, 0x01, ANY, "ISA bridge"},
	{0x06, 0x04, ANY, "PCI bridge"},
	{0x06, ANY, ANY, "bridge"},
	{0x07, 0x00, ANY, "serial controller"},
	{0x07, ANY, ANY, "communication controller"},
	{0x08, ANY, ANY, "system peripheral"},
	{0x09, ANY, ANY, "input device controller"},
	{0x0C, 0x03, 0x00, "USB controller (UHCI)"},
	{0x0C, 0x03, 0x10, "USB controller (OHCI)"},
	{0x0C, 0x03, 0x20, "USB controller (EHCI)"},
	{0x0C, 0x03, 0x30, "USB controller (xHCI)"},
	{0x0C, 0x03, ANY, "USB controller"},
	{0x0C, 0x05, ANY, "SMBus controller"},
	{0x0C, ANY, ANY, "serial bus controller"},
	{0x0D, ANY, ANY, "wireless controller"},
	{0x10, ANY, ANY, "encryption controller"},
	{0x11, ANY, ANY, "signal processing controller"},
	{0x12, ANY, ANY, "processing accelerator"},
};

} // namespace lspci::detail

namespace lspci {

std::string_view name_of(const pci::Device &device)
{
	for (const auto &kind : detail::KINDS) {
		if (kind.class_code == device.class_code && (kind.subclass == detail::ANY || kind.subclass == device.subclass)
			&& (kind.interface == detail::ANY || kind.interface == device.interface)) {
			return kind.name;
		}
	}
	return "unknown device"sv;
}

} // namespace lspci
