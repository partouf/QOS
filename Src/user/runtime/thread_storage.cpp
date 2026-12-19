// Each thread's block of thread-local storage (qos/runtime/thread_storage.h)
#include "qos/runtime/thread_storage.h"
#include "qos/abi/syscall.h"
#include "qos/runtime/system_call.h"

#include <cstdint>
#include <cstring>

// From user.ld: the template, and its alignment (the symbol's value)
extern "C" const char __tdata_start[], __tdata_end[], __tbss_end[], __tls_align[];

namespace qos::runtime::thread_storage::detail {

std::uintptr_t alignment()
{
	const auto align = reinterpret_cast<std::uintptr_t>(__tls_align);
	return align < sizeof(std::uintptr_t) ? sizeof(std::uintptr_t) : align;
}

std::uintptr_t round_up(const std::uintptr_t value, const std::uintptr_t align)
{
	return (value + align - 1) / align * align;
}

// The variables, rounded up to the alignment: the linker's offsets count
// back from the thread pointer by this much
std::uintptr_t variables_size()
{
	return round_up(static_cast<std::uintptr_t>(__tbss_end - __tdata_start), alignment());
}

#if !defined(__x86_64__)
void load_gs(const std::uint32_t selector)
{
	asm volatile("mov gs, %0" : : "r"(selector) : "memory");
}
#endif

} // namespace qos::runtime::thread_storage::detail

namespace qos::runtime::thread_storage {

std::uint32_t size()
{
	return detail::variables_size() + sizeof(std::uintptr_t) + detail::alignment() - 1;
}

Block make(const std::uintptr_t top)
{
	const auto align = detail::alignment();
	const auto thread_pointer = (top - sizeof(std::uintptr_t)) / align * align;
	const auto low = thread_pointer - detail::variables_size();
	const auto initialised = static_cast<std::size_t>(__tdata_end - __tdata_start);
	std::memcpy(reinterpret_cast<void *>(low), __tdata_start, initialised);
	std::memset(reinterpret_cast<void *>(low + initialised), 0, detail::variables_size() - initialised);
	*reinterpret_cast<std::uintptr_t *>(thread_pointer) = thread_pointer;
	return {thread_pointer, low};
}

void use(const std::uintptr_t thread_pointer)
{
#if defined(__x86_64__)
	system_call(syscall::SET_THREAD_BASE, thread_pointer);	// FS_BASE: the compiler's fs:[offset] reach it
#else
	detail::load_gs(system_call(syscall::SET_THREAD_BASE, thread_pointer));
#endif
}

std::uintptr_t current()
{
	return reinterpret_cast<std::uintptr_t>(__builtin_thread_pointer());
}

} // namespace qos::runtime::thread_storage
