// Test input for tools/cpp2asm.sh
#include "qos/square.h"

QOS_C_CALL int square(int x)
{
	return x * x;
}

// Pointer test: writes the result through a pointer
QOS_C_CALL void square_ptr(int x, int *out)
{
	*out = x * x;
}
