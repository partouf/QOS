add_executable(streamtest streamtest.cpp)
target_link_libraries(streamtest PRIVATE memory)
# a POSIX program: errno allowed (Src/user/CMakeLists.txt)
set_property(TARGET streamtest PROPERTY QOS_POSIX ON)
