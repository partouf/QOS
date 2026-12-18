add_executable(rlimtest rlimtest.cpp)
# a POSIX program: errno allowed (Src/user/CMakeLists.txt)
set_property(TARGET rlimtest PROPERTY QOS_POSIX ON)
