add_executable(forktest forktest.c)
# a POSIX program: errno allowed (Src/user/CMakeLists.txt)
set_property(TARGET forktest PROPERTY QOS_POSIX ON)
