add_executable(envtest envtest.cpp)
# a POSIX program: errno allowed (Src/user/CMakeLists.txt)
set_property(TARGET envtest PROPERTY QOS_POSIX ON)
