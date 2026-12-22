add_executable(perfstat perfstat.cpp)
target_link_libraries(perfstat PRIVATE cpus perf programs)
