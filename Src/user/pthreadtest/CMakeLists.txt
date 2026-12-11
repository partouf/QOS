add_executable(pthreadtest pthreadtest.cpp)
# POSIX threads as any CMake project asks for them: libpthread (-lpthread)
find_package(Threads REQUIRED)
target_link_libraries(pthreadtest PRIVATE Threads::Threads)
