add_executable(installer installer.cpp)
target_link_libraries(installer PRIVATE ata probe)
