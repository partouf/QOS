// The heap of a user program: grow_heap (the GROW_HEAP system call, under
// sbrk in Src/user/compat/posix/process.cpp and so under the C library's malloc).
// operator new and delete: new.cpp.
#include "qos/runtime/heap.h"
#include "qos/runtime/system_call.h"

#include <cstdint>

namespace qos::runtime {

// The system call underneath (qos/runtime/heap.h)
void *grow_heap(const std::uint32_t pages)
{
	const auto address = system_call(syscall::GROW_HEAP, pages);
	return address == syscall::ERROR ? nullptr : reinterpret_cast<void *>(address);
}

} // namespace qos::runtime
