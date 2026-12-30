#pragma once
#include <cstdint>
#include <initializer_list>
#include <string_view>

namespace installer::running {

// Runs the program, which shows its own lines; whether it ended with 0
bool ran(std::string_view path, std::initializer_list<std::string_view> arguments, std::uint32_t clearance);

} // namespace installer::running
