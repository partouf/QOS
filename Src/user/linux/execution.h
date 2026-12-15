// Running a file: the first, and exec, which puts another program in the
// place of the running one
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace linux_layer::execution {

// Run the file at path in place of what runs now, with the same number, open
// files (but those marked close-on-exec) and working directory:
//   - a static Linux program: its memory instead of the one before's;
//   - a script ("#!INTERPRETER [ARGUMENT]"): the interpreter, with the path;
//   - a QOS program: started with RUN (it can't take this one's place), and
//     its exit is this one's. It gets the arguments, the working directory
//     and, for descriptors 0 to 2 that lead to files, those files (written
//     at their ends).
// Only returns if it can't: minus Linux's error number, and nothing has
// changed. There is no check whether the file is marked executable: those
// copied onto a FAT volume elsewhere aren't.
std::int32_t run(std::string path, std::vector<std::string> arguments, std::vector<std::string> environment);

// execve: the same with its arguments
std::int32_t run(const char *path, const char *const *arguments, const char *const *environment);

} // namespace linux_layer::execution
