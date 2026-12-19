# The Wayland server (Docs/Wayland.md): the protocol code (protocol/, and
# protocol.h/.cpp generated from third_party/wayland by
# tools/wayland_protocol.py), the server core (server/, plain C++, host-tested
# by tools/tests/run.sh wayland_server) and the daemon (QOS's side).
set(wayland_xml ${QOS_ROOT}/third_party/wayland/wayland.xml ${QOS_ROOT}/third_party/wayland/xdg-shell.xml)
set(wayland_generated ${CMAKE_CURRENT_BINARY_DIR}/generated)
add_custom_command(
	OUTPUT ${wayland_generated}/protocol.h ${wayland_generated}/protocol.cpp
	COMMAND ${CMAKE_COMMAND} -E make_directory ${wayland_generated}
	COMMAND python3 ${QOS_ROOT}/tools/wayland_protocol.py ${wayland_generated}/protocol.h ${wayland_generated}/protocol.cpp ${wayland_xml}
	DEPENDS ${QOS_ROOT}/tools/wayland_protocol.py ${wayland_xml}
	COMMENT "Wayland protocol code")

# The protocol code for both sides: also for clients (Src/user/waytest)
add_library(wayland_protocol STATIC protocol/wire.cpp ${wayland_generated}/protocol.cpp)
target_include_directories(wayland_protocol PUBLIC protocol ${wayland_generated})

file(GLOB wayland_server_sources CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/server/*.cpp)
add_executable(wayland wayland.cpp display_screen.cpp connections.cpp shared_memory.cpp ${wayland_server_sources})
target_include_directories(wayland PRIVATE server)
target_link_libraries(wayland PRIVATE wayland_protocol display)
