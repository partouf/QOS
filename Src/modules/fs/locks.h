#pragma once
// Advisory locks on byte ranges of files (locks.cpp; the exports fs::lock,
// fs::test_lock and fs::release_locks in qos/modules/fs.h): one table for
// every program, without a fixed size, under a lock of its own. Nothing is
// allocated while it is held (the table grows and names are copied
// beforehand), since the boot processor takes it too: a program's locks go
// in its background work when the program ends (ended_programs.cpp).
// Waiting flows (wait) are recorded beside it and woken (threads::wake)
// whenever locks on their file are let go of; LOCKS_TOPIC tells others.
#include "qos/modules/fs.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace fs::locks {

// LOCKS_TOPIC made; false if it can't be (no waiter is ever woken then)
bool start();

// What a path given to the exports leads to, for the caller, as the table
// names it: links followed, under a mount of the memory layer its holder's
// own file, compared without regard to case. Nothing if it isn't a regular
// file fs locks.
std::optional<std::string> file_of(std::string_view path);

// As the exports, for owner (program, request.owner); file from file_of
LockResult lock(std::uint32_t program, const std::string &file, const LockRequest &request, LockAnswer &answer);
// lock, waiting while another owner's lock is in the way (woken when locks
// on file are let go of) up to timeout_ms (sockets::NO_TIME_LIMIT: none)
LockResult wait(std::uint32_t program, const std::string &file, const LockRequest &request, LockAnswer &answer,
	std::uint32_t timeout_ms);
LockResult test(std::uint32_t program, const std::string &file, const LockRequest &request, LockAnswer &answer);

// program's locks with id owner (EVERY_OWNER: any) on file (nothing: on
// every file) gone, waiters told; how many
std::uint32_t release(std::uint32_t program, const std::optional<std::string> &file, std::uint64_t owner);

// Every lock of program gone (it ended), waiters told
void forget(std::uint32_t program);

} // namespace fs::locks
