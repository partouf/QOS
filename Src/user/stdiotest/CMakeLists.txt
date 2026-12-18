add_executable(stdiotest stdiotest.cpp)
# a POSIX program: errno allowed (Src/user/CMakeLists.txt)
set_property(TARGET stdiotest PROPERTY QOS_POSIX ON)
