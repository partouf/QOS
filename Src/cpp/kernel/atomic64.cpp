// 64-bit values shared by processors (see qos/kernel/atomic64.h)
#include "qos/kernel/atomic64.h"

#include <atomic>
#include <cstdint>

namespace qos::atomic64 {

#if defined(__x86_64__)
// (cmpxchg8b's "A", EDX:EAX in 32-bit code, is RAX or RDX in 64-bit code)
QOS_CALL std::uint64_t load(const std::uint64_t &value)
{
	return std::atomic_ref<const std::uint64_t>(value).load();
}

QOS_CALL void store(std::uint64_t &value, const std::uint64_t wanted)
{
	std::atomic_ref<std::uint64_t>(value).store(wanted);
}
#else

QOS_CALL std::uint64_t load(const std::uint64_t &value)
{
	std::uint64_t result = 0;
	// equal to 0: 0 is written back; else the value comes into EDX:EAX
	asm volatile("lock cmpxchg8b qword ptr %1" : "+A"(result), "+m"(const_cast<std::uint64_t &>(value))
		: "b"(0), "c"(0) : "cc", "memory");
	return result;
}

QOS_CALL void store(std::uint64_t &value, const std::uint64_t wanted)
{
	auto found = load(value);
	for (bool is_stored = false; !is_stored;) {
		asm volatile("lock cmpxchg8b qword ptr %1" : "+A"(found), "+m"(value), "=@ccz"(is_stored)
			: "b"(static_cast<std::uint32_t>(wanted)), "c"(static_cast<std::uint32_t>(wanted >> 32)) : "memory");
	}
}

#endif

} // namespace qos::atomic64
