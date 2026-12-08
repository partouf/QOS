add_executable(jsontest jsontest.cpp)
target_include_directories(jsontest SYSTEM PRIVATE ${QOS_ROOT}/third_party/sajson/include)
