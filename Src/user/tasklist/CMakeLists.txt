add_executable(tasklist tasklist.cpp)
target_link_libraries(tasklist PRIVATE programs cpus thermal memory)
