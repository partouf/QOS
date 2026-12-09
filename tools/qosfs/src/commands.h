#pragma once

// The commands of the qosfs program. Each returns the exit code; errors
// are thrown as Error. Commands that change the image only change it in
// memory: main() saves it when the command succeeded.

#include "image.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace qosfs {

struct Options {
	bool force = false;	// also change core files, remove non-empty directories, format over a file
	bool grow = false;	// make the image longer when there is no free run big enough
};

using Arguments = std::vector<std::string>;

// Throws Error with the message and a pointer to --help.
[[noreturn]] void usage_error(std::string_view message);

// read_commands.cpp
int command_ls(Image &image, const Arguments &args);
int command_cat(Image &image, const Arguments &args);
int command_get(Image &image, const Arguments &args);
int command_info(Image &image);

// write_commands.cpp
int command_put(Image &image, const Arguments &args, const Options &options);
int command_rm(Image &image, const Arguments &args, const Options &options);
int command_chmod(Image &image, const Arguments &args, const Options &options);
int command_chgrp(Image &image, const Arguments &args, const Options &options);
int command_mkdir(Image &image, const Arguments &args, const Options &options);
int command_rmdir(Image &image, const Arguments &args, const Options &options);
int command_format(const std::filesystem::path &path, const Arguments &args, const Options &options);

// check_command.cpp
int command_check(Image &image);

} // namespace qosfs
