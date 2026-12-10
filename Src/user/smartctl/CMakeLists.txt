add_executable(smartctl smartctl.cpp)
target_link_libraries(smartctl PRIVATE ata)
