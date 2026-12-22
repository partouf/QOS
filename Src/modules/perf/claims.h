#pragma once
// Which counter of which processor counts what for whom (perf::claim and
// perf::release, qos/modules/perf.h): a table per processor, under one
// lock; a program's claims go when it ends (programs::TOPIC)
#include <cstdint>

namespace perf::claims {

// The table, after counters::start(): what it set counting stays, for
// every program
void start();

// A counter of the calling processor that counts selection for the
// calling program (rdpmc's number), NO_COUNTER if there is none
std::uint32_t claim(std::uint64_t selection);

// One claim of the calling program on processor cpu's counter given back
bool release(std::uint32_t cpu, std::uint32_t counter);

} // namespace perf::claims
