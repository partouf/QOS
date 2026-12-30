add_executable(usertest usertest.cpp)
# a POSIX program: errno allowed (Src/user/CMakeLists.txt)
set_property(TARGET usertest PROPERTY QOS_POSIX ON)
