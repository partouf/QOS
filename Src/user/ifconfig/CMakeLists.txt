add_executable(ifconfig ifconfig.cpp)
target_link_libraries(ifconfig PRIVATE netdev netstack)
