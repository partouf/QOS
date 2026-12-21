# libarchive's configure asks for most functions and libraries by linking a
# test program; QOS's toolchain only compiles them (every such check would
# pass). QOS's compiler links real programs, so here the checks link.
set(CMAKE_TRY_COMPILE_TARGET_TYPE EXECUTABLE)
