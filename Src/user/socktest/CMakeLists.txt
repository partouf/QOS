add_executable(socktest socktest.cpp)
target_link_libraries(socktest PRIVATE netsockets randomness)
# a POSIX program: errno allowed (Src/user/CMakeLists.txt)
set_property(TARGET socktest PROPERTY QOS_POSIX ON)
