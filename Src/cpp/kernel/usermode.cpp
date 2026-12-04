// Running code in ring 3 (see qos/kernel/usermode.h)
#include "qos/kernel/usermode.h"
#include "qos/kernel/gdt.h"
#include "qos/kernel/stacks.h"
#include "qos/abi/syscall.h"

#include <cstdint>

extern "C" {
QOS_CALL std::uint32_t enter_user(std::uintptr_t entry, std::uintptr_t user_stack, std::uint32_t *return_esp);
[[noreturn]] QOS_CALL void exit_to_kernel(std::uint32_t code, std::uint32_t return_esp);
}

// Internal to this file
namespace qos::usermode::detail {

constexpr std::uint32_t KERNEL_STACK_PAGES = 4;

// Where EXIT returns to (the kernel's ESP inside enter_user); 0 when no
// program runs. Constant-initialised, no constructors.
std::uint32_t return_esp = 0;
qos::stacks::Stack kernel_stack = {0, 0, 0};	// for system calls from ring 3

} // namespace qos::usermode::detail

using namespace qos::usermode::detail;

namespace qos::usermode {

QOS_CALL std::uint32_t run(const paging::Space space, const std::uintptr_t entry, const std::uintptr_t user_stack_top)
{
	if (kernel_stack.top == 0 && !stacks::allocate(KERNEL_STACK_PAGES, kernel_stack)) {
		return syscall::ERROR;
	}
	gdt::set_kernel_stack(kernel_stack.top);

	paging::activate(space);
	const auto code = enter_user(entry, user_stack_top, &return_esp);
	paging::activate(paging::kernel_space());
	return_esp = 0;
	return code;
}

bool running()
{
	return return_esp != 0;
}

QOS_CALL void exit(const std::uint32_t code)
{
	exit_to_kernel(code, return_esp);
}

} // namespace qos::usermode
