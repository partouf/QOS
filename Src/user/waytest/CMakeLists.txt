add_executable(waytest waytest.cpp)
target_link_libraries(waytest PRIVATE wayland_protocol display)
