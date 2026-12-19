add_executable(pathtest pathtest.cpp)
# a POSIX program: errno allowed (Src/user/CMakeLists.txt)
set_property(TARGET pathtest PROPERTY QOS_POSIX ON)
