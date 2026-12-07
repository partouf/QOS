#pragma once
// A line of text built in a fixed buffer, without the heap
// (Src/cpp/common/text_line.cpp): for log lines in modules. What doesn't
// fit is cut off.
//
//   qos::TextLine line;
//   line.add("ata: write sector ").add_number(lba).add("\n");
//   debug::log(line.view());

#include <cstdint>
#include <string_view>

namespace qos {

class TextLine {
public:
	static constexpr std::uint32_t CAPACITY = 160;

	TextLine &add(std::string_view text);
	TextLine &add_number(std::uint32_t value);	// decimal
	TextLine &add_hex(std::uint32_t value);	// 0x and 8 digits
	std::string_view view() const;

private:
	char characters_[CAPACITY]{};
	std::uint32_t length_ = 0;
};

} // namespace qos
