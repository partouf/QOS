#pragma once

// tlstest: a thread-local variable of another file (elsewhere.cpp)
namespace tlstest::elsewhere {

extern thread_local int value;	// 7 at each thread's start

// value's address in the calling thread, as that file sees it
int *address();

} // namespace tlstest::elsewhere
