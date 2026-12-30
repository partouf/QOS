add_executable(useradd useradd.cpp ../accounts/changes.cpp ../accounts/home.cpp)
target_link_libraries(useradd PRIVATE userenv)
