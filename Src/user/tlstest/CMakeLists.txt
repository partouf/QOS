add_executable(tlstest tlstest.cpp elsewhere.cpp)
find_package(Threads REQUIRED)
target_link_libraries(tlstest PRIVATE Threads::Threads threads)
