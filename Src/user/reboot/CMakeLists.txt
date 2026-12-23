add_executable(reboot reboot.cpp)
target_link_libraries(reboot PRIVATE ata acpi)
