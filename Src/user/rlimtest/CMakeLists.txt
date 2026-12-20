add_executable(rlimtest rlimtest.cpp)
# a POSIX program: errno allowed (Src/user/CMakeLists.txt); threads for RLIMIT_NTHR
find_package(Threads REQUIRED)
target_link_libraries(rlimtest PRIVATE Threads::Threads)
set_property(TARGET rlimtest PROPERTY QOS_POSIX ON)
