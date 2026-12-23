add_executable(tmptest tmptest.cpp)
# a POSIX program: errno allowed (Src/user/CMakeLists.txt)
set_property(TARGET tmptest PROPERTY QOS_POSIX ON)
target_link_libraries(tmptest PRIVATE memory)
