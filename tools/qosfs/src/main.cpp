// qosfs: reads and writes QOS file system images (Output/qos.img,
// Output/floppy.img, Output/scratch.img, ...) on the build machine.
// The format is described in format.h and Docs/FileSys.txt.

#include "commands.h"
#include "error.h"

#include <cstdio>
#include <exception>
#include <format>
#include <print>

namespace qosfs::main::detail {

constexpr std::string_view USAGE = R"(usage: qosfs IMAGE COMMAND [ARGUMENTS] [--force] [--grow]

Reads and writes a QOS file system image (Docs/FileSys.txt).
Paths are "name" (root) or "directory/name".

  ls [PATH...]              list the root and every directory, or the given ones
                            (columns: attributes, first sector, sectors, bytes, name)
  cat PATH...               write files to stdout
  get PATH [HOSTFILE]       copy a file out (default: its name here; - = stdout)
  put [-x] [-m] [-g GROUP] HOSTFILE PATH
                            create a file or replace its contents (- = stdin);
                            -x marks it executable, -m a module, -g sets its
                            owning group (0-9; a new file: 4, users); it stays
                            where it is if it fits
  rm PATH...                remove files (their sectors become free)
  chmod +x|-x|+m|-m PATH... set or clear the executable flag (x) or the
                            module flag (m)
  chgrp GROUP PATH...       set the owning group (0 system, 1 modules, 2 daemons,
                            3 privileged users, 4 users, up to 9)
  mkdir NAME...             add a directory (a free sector for its table)
  rmdir NAME...             remove empty directories
  info                      size, counts and free space
  check                     check the tables: names, ranges, overlaps
  format [SIZE]             make a new empty image (default 1440K; no boot sector)

  --force   also change core files (QCore, QCore2, QKernel: the loaders expect
            them where they are), remove non-empty directories, format over a file
  --grow    make the image longer when there is no free run big enough
            (don't use it on floppy.img: a floppy must stay 1.44MB)
)";

// Runs a command on an opened image; saves it if the command succeeded.
int run_on_image(const std::string &command, qosfs::Image &image, const qosfs::Arguments &args,
	const qosfs::Options &options)
{
	int result = 0;
	if (command == "ls") {
		result = qosfs::command_ls(image, args);
	} else if (command == "cat") {
		result = qosfs::command_cat(image, args);
	} else if (command == "get") {
		result = qosfs::command_get(image, args);
	} else if (command == "info") {
		result = qosfs::command_info(image);
	} else if (command == "check") {
		result = qosfs::command_check(image);
	} else if (command == "put") {
		result = qosfs::command_put(image, args, options);
	} else if (command == "rm") {
		result = qosfs::command_rm(image, args, options);
	} else if (command == "chmod") {
		result = qosfs::command_chmod(image, args, options);
	} else if (command == "chgrp") {
		result = qosfs::command_chgrp(image, args, options);
	} else if (command == "mkdir") {
		result = qosfs::command_mkdir(image, args, options);
	} else if (command == "rmdir") {
		result = qosfs::command_rmdir(image, args, options);
	} else {
		qosfs::usage_error(std::format("unknown command {}", command));
	}
	image.save();
	return result;
}

int run(int argc, char **argv)
{
	qosfs::Options options;
	qosfs::Arguments words;
	for (int i = 1; i < argc; ++i) {
		const std::string_view argument = argv[i];
		if (argument == "--help" || argument == "-h") {
			std::print("{}", USAGE);
			return 0;
		}
		if (argument == "--force") {
			options.force = true;
		} else if (argument == "--grow") {
			options.grow = true;
		} else {
			words.emplace_back(argument);
		}
	}
	if (words.size() < 2) {
		std::print(stderr, "{}", USAGE);
		return 2;
	}
	const std::filesystem::path path = words[0];
	const std::string command = words[1];
	const qosfs::Arguments args(words.begin() + 2, words.end());

	if (command == "format") {
		return qosfs::command_format(path, args, options);
	}
	qosfs::Image image(path);
	return run_on_image(command, image, args, options);
}

} // namespace qosfs::main::detail

namespace qosfs {

void usage_error(std::string_view message)
{
	throw Error(std::format("{} (qosfs --help for usage)", message));
}

} // namespace qosfs

int main(int argc, char **argv)
{
	try {
		return qosfs::main::detail::run(argc, argv);
	} catch (const std::exception &error) {
		std::fflush(stdout);
		std::println(stderr, "qosfs: {}", error.what());
		return 1;
	}
}
