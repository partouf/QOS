add_executable(hardware hardware.cpp module_file.cpp matching.cpp this_machine.cpp ../lspci/class_names.cpp)
target_link_libraries(hardware PRIVATE pci)
include(${QOS_ROOT}/cmake/OptionalModules.cmake)
qos_optional_modules(hardware usb)
