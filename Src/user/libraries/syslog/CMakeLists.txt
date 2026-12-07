# libsyslog: lib/libsyslog.so (include/syslog/syslog.h); programs link it
# with target_link_libraries(NAME PRIVATE syslog)
add_library(syslog SHARED logger.cpp message.cpp)
target_include_directories(syslog PUBLIC include)
target_link_libraries(syslog PRIVATE netsockets)
