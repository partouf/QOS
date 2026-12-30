// Linux programs' system calls, passed on to their LINUX_ENTRY (see calls.h)
#include "calls.h"

#include "qos/abi/syscall.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/program.h"
#include "qos/memory.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace qos::syscall::detail {

std::uint32_t linux_entry_call(const std::uintptr_t address)
{
	auto *program = qos::program::caller();
	// one that can't be an address would fault at IRET, in the kernel
	if (program == nullptr || (address != 0 && !qos::paging::user_readable(address, 1))) {
		return qos::syscall::ERROR;
	}
	program->linux_entry = address;
	return 0;
}

// A Linux system call of a program with a LINUX_ENTRY: ring 3 goes on
// there, as after a CALL. False if it isn't one, or its stack has no room.
bool pass_to_linux_entry(qos::syscall::Frame &frame)
{
#if defined(__x86_64__)
	// The entry finds the address to go back to at [RSP], the caller's RSP
	// at [RSP + 8]: below the caller's red zone (128 bytes the System V ABI
	// lets a function use below RSP, which a SYSCALL leaves alone)
	constexpr std::uint64_t RED_ZONE = 128;
	constexpr std::uint64_t ALIGNMENT = 16;
	const auto *program = qos::program::current();
	if (frame.rax >= qos::syscall::FIRST || program == nullptr || program->linux_entry == 0 || frame.user_rsp < RED_ZONE + 2 * ALIGNMENT) {
		return false;
	}
	const std::uint64_t words[2] = {frame.rip, frame.user_rsp};
	const auto top = ((frame.user_rsp - RED_ZONE) & ~(ALIGNMENT - 1)) - sizeof(words);
	if (!qos::paging::user_writable(top, sizeof(words))) {
		return false;
	}
	memcpy(reinterpret_cast<void *>(top), words, sizeof(words));
	frame.user_rsp = top;
	frame.rip = program->linux_entry;	// checked in linux_entry_call; no code there: the program faults, not QKernel
	return true;
#else
	const auto *program = qos::program::current();
	if (frame.eax >= qos::syscall::FIRST || program == nullptr || program->linux_entry == 0
		|| !qos::paging::user_writable(frame.user_esp - sizeof(frame.eip), sizeof(frame.eip))) {
		return false;
	}
	frame.user_esp -= sizeof(frame.eip);
	memcpy(reinterpret_cast<void *>(frame.user_esp), &frame.eip, sizeof(frame.eip));
	frame.eip = program->linux_entry;	// no such code there: the program faults, not QKernel
	return true;
#endif
}

} // namespace qos::syscall::detail
