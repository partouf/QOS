add_executable(duptest duptest.c)
# a POSIX program: errno allowed (Src/user/CMakeLists.txt)
set_property(TARGET duptest PROPERTY QOS_POSIX ON)
