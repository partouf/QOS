add_executable(socktest socktest.cpp)
target_link_libraries(socktest PRIVATE netsockets randomness)
