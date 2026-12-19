add_executable(memfdtest memfdtest.c)
# a POSIX program: errno allowed (Src/user/CMakeLists.txt)
set_property(TARGET memfdtest PROPERTY QOS_POSIX ON)
