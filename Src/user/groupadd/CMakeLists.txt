add_executable(groupadd groupadd.cpp ../accounts/changes.cpp)
target_link_libraries(groupadd PRIVATE userenv)
