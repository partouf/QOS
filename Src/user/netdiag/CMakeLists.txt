add_executable(netdiag netdiag.cpp)
# libposix's sockets
target_link_libraries(netdiag PRIVATE netdev netsockets netstack pci randomness)
set_property(TARGET netdiag PROPERTY QOS_POSIX ON)
