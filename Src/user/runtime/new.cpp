// operator new and delete of programs without exceptions, on malloc and
// free, the nothrow forms too (they give nullptr when malloc fails). A
// failed new ends the program with "out of memory" instead of throwing.
// Programs with exceptions get libstdc++'s own (the port libstdcxx's
// libstdc++_eh.a, linked ahead of the runtime by tools/qos-driver.sh), which
// throw std::bad_alloc; these are weak, so where both are linked (the
// runtime's own code uses new), libstdc++'s take over.
#include "qos/abi/syscall.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <cstddef>
#include <cstdlib>
#include <new>
#include <string_view>

using namespace std::literals;

namespace qos::runtime::heap::detail {

[[noreturn]] void out_of_memory()
{
	qos::runtime::stream::err().write("out of memory\n"sv);
	qos::runtime::exit(qos::syscall::ERROR);
}

} // namespace qos::runtime::heap::detail

[[gnu::weak]] void *operator new(const std::size_t size)
{
	void *block = std::malloc(size == 0 ? 1 : size);
	if (block == nullptr) {
		qos::runtime::heap::detail::out_of_memory();
	}
	return block;
}

[[gnu::weak]] void *operator new[](const std::size_t size)
{
	return operator new(size);
}

[[gnu::weak]] void *operator new(const std::size_t size, const std::nothrow_t &) noexcept
{
	return std::malloc(size == 0 ? 1 : size);
}

[[gnu::weak]] void *operator new[](const std::size_t size, const std::nothrow_t &) noexcept
{
	return std::malloc(size == 0 ? 1 : size);
}

[[gnu::weak]] void operator delete(void *block) noexcept
{
	std::free(block);
}

[[gnu::weak]] void operator delete[](void *block) noexcept
{
	std::free(block);
}

[[gnu::weak]] void operator delete(void *block, std::size_t) noexcept
{
	std::free(block);
}

[[gnu::weak]] void operator delete[](void *block, std::size_t) noexcept
{
	std::free(block);
}

[[gnu::weak]] void operator delete(void *block, const std::nothrow_t &) noexcept
{
	std::free(block);
}

[[gnu::weak]] void operator delete[](void *block, const std::nothrow_t &) noexcept
{
	std::free(block);
}

// <new> declares it; libstdc++'s own definition is in its library (only
// programs with exceptions link it)
[[gnu::weak]] extern const std::nothrow_t std::nothrow{};
