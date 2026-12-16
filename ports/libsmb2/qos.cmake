# libsmb2 on QOS (ports/libsmb2.sh: read at the end of its project()).
# Its CMake looks for strong random numbers only on systems it knows by
# name, and without them the library takes random(), saying nothing:
# picolibc's arc4random_buf instead, which getentropy feeds (the module
# randomness).
add_compile_definitions(HAVE_ARC4RANDOM_BUF)
# picolibc declares getlogin_r only with this
add_compile_definitions(_POSIX_THREAD_SAFE_FUNCTIONS=200809L)
