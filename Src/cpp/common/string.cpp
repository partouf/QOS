// The C name strlen, for g++ and the freestanding headers (see qos/string.h)
#include "qos/string.h"

#include <cstddef>

extern "C" std::size_t strlen(const char *s)
{
	return qos::strlen(s);
}
