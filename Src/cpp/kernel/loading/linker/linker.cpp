// Shared libraries for programs (see qos/kernel/linker.h); the work is in
// detail/: the places every program shares (places.cpp), one link
// (link.cpp) and its relocations (relocate.cpp)
#include "qos/kernel/linker.h"

#include "detail/link.h"
#include "detail/places.h"

#include <cstdint>

namespace qos::linker {

QOS_CALL bool link(const program::Files &files, const elf::ProgramHeader *headers, const std::uint32_t count,
	Linked &linked, program::Failure &failure)
{
	linked.count = 0;
	failure.library.length = 0;
	detail::Link link{files, failure};
	return link.run(headers, count, linked);
}

QOS_CALL void retain(const std::uint8_t *held, const std::uint32_t count)
{
	detail::retain_places(held, count);	// RESIDENT: the program copied uses them
}

QOS_CALL void release(const std::uint8_t *held, const std::uint32_t count)
{
	for (std::uint32_t i = 0; i < count; ++i) {
		detail::drop_place(held[i]);
	}
}

} // namespace qos::linker
