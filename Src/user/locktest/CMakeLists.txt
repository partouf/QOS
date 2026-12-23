add_executable(locktest locktest.c subscription.cpp)
# a POSIX program: errno allowed (Src/user/CMakeLists.txt)
set_property(TARGET locktest PROPERTY QOS_POSIX ON)
