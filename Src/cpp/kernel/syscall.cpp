// System calls (see qos/syscall.h)
#include "qos/syscall.h"
#include "qos/idt.h"
#include "qos/vga.h"

#include <cstdint>
#include <string_view>

extern "C" char SYSCALL_ENTRY[];	// syscall.inc

// Internal to this file
namespace qos::syscall::detail {

constexpr std::uint8_t DPL_USER = 3;

std::uint32_t exit(const std::uint32_t code)
{
	// Returning to the kernel needs a running program, whose start point
	// the kernel saved (part 3c). There is none yet.
	(void)code;
	return qos::syscall::ERROR;
}

std::uint32_t debug_print(const std::uint32_t pointer, const std::uint32_t length)
{
	// TODO: check that [pointer, pointer + length) is the caller's memory
	vga_print(std::string_view{reinterpret_cast<const char *>(pointer), length});
	return length;
}

} // namespace qos::syscall::detail

using namespace qos::syscall::detail;

namespace qos::syscall {

QOS_CALL void init()
{
	idt::set_gate(VECTOR, SYSCALL_ENTRY, DPL_USER);
}

} // namespace qos::syscall

QOS_C_CALL void syscall_handler(qos::syscall::Frame *frame)
{
	using namespace qos::syscall;
	switch (frame->eax) {
	case EXIT:
		frame->eax = exit(frame->ebx);
		break;
	case DEBUG_PRINT:
		frame->eax = debug_print(frame->ebx, frame->ecx);
		break;
	default:
		frame->eax = ERROR;
		break;
	}
}
