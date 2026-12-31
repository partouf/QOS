add_executable(netmod netmod.cpp ../hardware/module_file.cpp ../hardware/matching.cpp ../hardware/this_machine.cpp
	../update/client.cpp ../update/protocol.cpp)
target_link_libraries(netmod PRIVATE pci)
include(${QOS_ROOT}/cmake/OptionalModules.cmake)
qos_optional_modules(netmod usb)
