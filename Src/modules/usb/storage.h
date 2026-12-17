#pragma once

// USB disks (namespace usb::storage): sticks, card readers: whatever speaks
// the mass storage class's bulk-only transport with SCSI commands. Read only
// for now. Each disk is a place for files (fs::add_disk): "usb", a card
// reader "card", a second one "usb2", "card2", ... What is in it is looked at
// when somebody uses it, at most once a second, so cards come and go without
// anything running for it.

#include "bulk.h"

#include <cstdint>

namespace usb::storage {

// The class's interface is interface of device, which stays for good; whether
// it has a disk
bool add(BulkDevice &device, std::uint8_t interface);

} // namespace usb::storage
