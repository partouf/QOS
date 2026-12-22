#pragma once
// The driver's lines on the screen (and COM1), each begun with "bce N: ",
// so a failure on a machine shows which step it was (Docs/Bce.md lists them)

#include "qos/text_line.h"

#include <cstdint>
#include <string_view>

namespace bce::report {

// A line begun with "bce N: "
qos::TextLine line(std::uint32_t card);

// line on the screen, with a newline
void say(const qos::TextLine &line);

// "bce N: text"
void say(std::uint32_t card, std::string_view text);

// Two hexadecimal digits ("0A"), for MAC addresses and PCI locations
qos::TextLine &add_byte(qos::TextLine &line, std::uint8_t value);

} // namespace bce::report
