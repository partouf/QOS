add_executable(lspci lspci.cpp class_names.cpp)
target_link_libraries(lspci PRIVATE pci)
