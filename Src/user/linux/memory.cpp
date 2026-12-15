// The Linux system calls for memory (memory.h)
#include "memory.h"
#include "translation.h"

#include "qos/runtime/pages.h"
#include "qos/runtime/system_call.h"

#include <cerrno>
#include <sys/mman.h>

namespace linux_layer::memory {

std::int32_t map(const std::uint32_t length, const std::uint32_t protection, const std::uint32_t flags,
	const std::uint32_t descriptor)
{
	if ((protection & PROT_EXEC) != 0) {
		return -EACCES;
	}
	// Linux's flags have the values of QOS's C library
	void *memory = mmap(nullptr, length, static_cast<int>(protection), static_cast<int>(flags), static_cast<int>(descriptor), 0);
	return memory == MAP_FAILED ? -translation::linux_error(errno)
		: static_cast<std::int32_t>(reinterpret_cast<std::uintptr_t>(memory));
}

std::int32_t unmap(const std::uintptr_t address, const std::uint32_t length)
{
	return translation::result_of(munmap(reinterpret_cast<void *>(address), length));
}

std::int32_t protect(const std::uintptr_t address, const std::uint32_t length, const std::uint32_t protection)
{
	if ((protection & PROT_WRITE) != 0 && (protection & PROT_EXEC) != 0) {
		return -EACCES;
	}
	const auto wanted = (protection & PROT_EXEC) != 0 ? qos::syscall::Protection::EXECUTABLE
		: (protection & PROT_WRITE) != 0 ? qos::syscall::Protection::WRITABLE : qos::syscall::Protection::READ_ONLY;
	const auto pages = length / qos::runtime::PAGE_SIZE + (length % qos::runtime::PAGE_SIZE != 0 ? 1 : 0);
	return length == 0 || qos::runtime::protect_pages(address, pages, wanted) ? 0 : -EACCES;
}

std::int32_t set_thread_area(UserDescriptor &descriptor)
{
	constexpr std::uint32_t ANY_ENTRY = 0xFFFFFFFF;
	constexpr std::uint32_t SELECTOR_SHIFT = 3;
	static std::uint32_t entry = ANY_ENTRY;	// the same for every thread
	if (descriptor.entry_number != ANY_ENTRY && descriptor.entry_number != entry) {
		return -EINVAL;
	}
	entry = qos::runtime::system_call(qos::syscall::SET_THREAD_BASE, descriptor.base) >> SELECTOR_SHIFT;
	descriptor.entry_number = entry;
	return 0;
}

} // namespace linux_layer::memory
