add_executable(ntpdate ntpdate.cpp sntp.cpp)
# libposix's sockets
target_link_libraries(ntpdate PRIVATE netsockets randomness)
