add_executable(unixtest unixtest.c)
# a POSIX program: errno allowed (Src/user/CMakeLists.txt)
set_property(TARGET unixtest PROPERTY QOS_POSIX ON)
