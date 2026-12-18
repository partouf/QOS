add_executable(ntpdate ntpdate.cpp sntp.cpp)
# libposix's sockets
target_link_libraries(ntpdate PRIVATE netsockets randomness)
# a POSIX program: errno allowed (Src/user/CMakeLists.txt)
set_property(TARGET ntpdate PROPERTY QOS_POSIX ON)
