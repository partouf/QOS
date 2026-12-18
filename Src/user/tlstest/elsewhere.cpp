// tlstest: a thread-local variable defined in another file than the one
// that uses it (reached through the GOT's offset, the initial-exec model,
// which the linker turns into a fixed one)
#include "elsewhere.h"

namespace tlstest::elsewhere {

thread_local int value = 7;

int *address()
{
	return &value;
}

} // namespace tlstest::elsewhere
