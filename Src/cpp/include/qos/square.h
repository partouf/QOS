#pragma once

// Test functions for the C++ toolchain (Src/cpp/square.cpp)

#include "qos/qos.h"

// x * x
QOS_C_CALL int square(int x);

// *out = x * x
QOS_C_CALL void square_ptr(int x, int *out);
