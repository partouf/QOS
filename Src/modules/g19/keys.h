#pragma once

// The G19's keys (namespace g19::keys): the LCD's keys come on interrupt IN
// 0x81, the G- and M-keys on 0x83; what went down or up is published on
// the topic g19.keys (qos/modules/g19.h).

#include "qos/modules/usb.h"

namespace g19::keys {

// The topic made and both endpoints listened to; false if not
bool start(usb::Claimed device);

} // namespace g19::keys
