add_executable(proctest proctest.cpp)
# a POSIX program: errno allowed (Src/user/CMakeLists.txt)
set_property(TARGET proctest PROPERTY QOS_POSIX ON)
