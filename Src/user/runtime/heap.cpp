// The heap of a user program: grow_heap (the GROW_HEAP system call, under
// sbrk in Src/user/posix/process.cpp and so under the C library's malloc)
// and operator new / delete on malloc / free, the nothrow forms too
// (they give nullptr when malloc fails).
#include "qos/runtime/heap.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"
#include "qos/runtime/system_call.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <string_view>

using namespace std::literals;

namespace qos::runtime {

// The system call underneath (qos/runtime/heap.h)
void *grow_heap(const std::uint32_t pages)
{
	const auto address = system_call(syscall::GROW_HEAP, pages);
	return address == syscall::ERROR ? nullptr : reinterpret_cast<void *>(address);
}

} // namespace qos::runtime

namespace qos::runtime::heap::detail {

[[noreturn]] void out_of_memory()
{
	qos::runtime::stream::err().write("out of memory\n"sv);
	qos::runtime::exit(qos::syscall::ERROR);
}

} // namespace qos::runtime::heap::detail

// No exceptions: a failed new ends the program instead of throwing
void *operator new(const std::size_t size)
{
	void *block = std::malloc(size == 0 ? 1 : size);
	if (block == nullptr) {
		qos::runtime::heap::detail::out_of_memory();
	}
	return block;
}

void *operator new[](const std::size_t size)
{
	return operator new(size);
}

void *operator new(const std::size_t size, const std::nothrow_t &) noexcept
{
	return std::malloc(size == 0 ? 1 : size);
}

void *operator new[](const std::size_t size, const std::nothrow_t &) noexcept
{
	return std::malloc(size == 0 ? 1 : size);
}

void operator delete(void *block) noexcept
{
	std::free(block);
}

void operator delete[](void *block) noexcept
{
	std::free(block);
}

void operator delete(void *block, std::size_t) noexcept
{
	std::free(block);
}

void operator delete[](void *block, std::size_t) noexcept
{
	std::free(block);
}

void operator delete(void *block, const std::nothrow_t &) noexcept
{
	std::free(block);
}

void operator delete[](void *block, const std::nothrow_t &) noexcept
{
	std::free(block);
}

// <new> declares it; libstdc++'s own definition is in its library, which
// programs don't link
const std::nothrow_t std::nothrow{};
