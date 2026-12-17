#pragma once

#include <cstdint>

namespace qos {

// A GUID as stored on disk (mixed endian: the first three groups little
// endian) as text, 36 characters: "C12A7328-F81F-11D2-BA4B-00A0C93EC93B"
void format_guid(const std::uint8_t (&guid)[16], char (&text)[36]);

} // namespace qos
