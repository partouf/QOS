#pragma once
// The environment of libposix (environment.cpp)

namespace qos::posix::environment {

// Fill environ from the environment group (qos::runtime::userenv_group()):
// the runtime calls it once, after joining the group and before the
// constructors, so main's envp holds the variables too
void load();

} // namespace qos::posix::environment
