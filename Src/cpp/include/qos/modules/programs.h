#pragma once

// The interface of QKernel's module programs (Src/cpp/kernel/programs_module.cpp,
// kernel side qos/kernel/programs.h): what modules need to know about the
// programs they serve. Plain C++: it needs nothing from QOS. For modules
// only; QKernel registers it before it loads any module, and a module links
// against Output/libprograms.so.
//
// Every program has a number, 1, 2, ... in the order they are loaded, never
// reused. A module that keeps something per program (the module channels:
// where its standard streams lead) asks programs::current() whose call it
// is serving, and subscribes to TOPIC to learn when a program ends:
//
//   mailbox = events::open_mailbox();
//   events::subscribe(mailbox, events::find_topic(programs::TOPIC), events::ANY);
//   ... later, in an export:
//   while (events::receive(mailbox, event)) {
//       if (event.kind == programs::ENDED) { forget event.key }
//   }

#include <cstdint>
#include <string_view>

namespace programs {

// The topic (modules only): kind ENDED, key = the program's number, when
// its address space is gone
constexpr std::string_view TOPIC = "kernel.programs";
constexpr std::uint32_t ENDED = 1;

constexpr std::uint32_t NONE = 0;	// no program

// programs::current() -> the number of the program running now (also
// while one of its module calls runs), NONE if none
std::uint32_t current();

} // namespace programs
