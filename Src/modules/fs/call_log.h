#pragma once
// fs's log of what it was asked (call_log.cpp), on COM1 (debug::log)

#include <string_view>

namespace fs::call_log {

// "fs: WHAT PATH[ -> TO]: RESULT"
void call(std::string_view what, std::string_view path, std::string_view to, std::string_view result);

} // namespace fs::call_log
