add_executable(devtest devtest.cpp)
target_link_libraries(devtest PRIVATE randomness)
# a POSIX program: errno allowed (Src/user/CMakeLists.txt)
set_property(TARGET devtest PROPERTY QOS_POSIX ON)
