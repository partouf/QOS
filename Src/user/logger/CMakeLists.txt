add_executable(logger logger.cpp)
target_link_libraries(logger PRIVATE syslog)
