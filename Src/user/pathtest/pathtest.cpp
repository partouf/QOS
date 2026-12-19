// pathtest: long paths and names on the data partition (FAT32, long
// names): a directory and a file whose path is far longer than the old
// limits (64 bytes in libposix, the runtime and channels; 44 for a name in
// fs::Entry), made, written, read back, found in listings (readdir,
// fs::entry, std::filesystem), the file removed again. Exits with the number of checks
// that failed.
#include "qos/modules/fs.h"
#include "qos/runtime/print.h"

#include <dirent.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <filesystem>
#include <string>
#include <string_view>

namespace pathtest::detail {

using namespace std::literals;

int failed = 0;

void check(const std::string_view what, const bool ok)
{
	qos::runtime::println("{} {}", ok ? "pass" : "FAIL", what);
	failed += ok ? 0 : 1;
}

constexpr std::string_view DIRECTORY = "/data/a directory whose name is longer than the old limit of forty-four";
constexpr std::string_view NAME = "and a file in it with a name of more than sixty-four characters, too.txt";
constexpr std::string_view TEXT = "long paths work\n";

} // namespace pathtest::detail

int main()
{
	namespace detail = pathtest::detail;
	const std::string directory{detail::DIRECTORY};
	const std::string path = directory + "/" + std::string{detail::NAME};
	detail::check("mkdir", mkdir(directory.c_str(), 0755) == 0);

	FILE *file = fopen(path.c_str(), "w");
	detail::check("fopen to write", file != nullptr);
	if (file != nullptr) {
		detail::check("fwrite", fwrite(detail::TEXT.data(), 1, detail::TEXT.size(), file) == detail::TEXT.size());
		fclose(file);
	}
	char read[64] = {};
	file = fopen(path.c_str(), "r");
	detail::check("fopen to read", file != nullptr);
	if (file != nullptr) {
		const auto count = fread(read, 1, sizeof(read), file);
		detail::check("read back", std::string_view{read, count} == detail::TEXT);
		fclose(file);
	}
	struct stat status;
	detail::check("stat: its size", stat(path.c_str(), &status) == 0 && status.st_size == static_cast<off_t>(detail::TEXT.size()));

	bool by_readdir = false;
	if (DIR *listing = opendir(directory.c_str()); listing != nullptr) {
		while (const dirent *entry = readdir(listing)) {
			by_readdir = by_readdir || entry->d_name == detail::NAME;
		}
		closedir(listing);
	}
	detail::check("opendir, readdir: the whole name", by_readdir);

	fs::Entry entry;
	std::string name;
	detail::check("fs::entry: the whole name", fs::entry(directory.substr(1), 0, entry, name) && name == detail::NAME
		&& entry.name_length == detail::NAME.size());
	detail::check("fs::status: the last part as name", fs::status(path.substr(1), entry, name) && name == detail::NAME);

	bool by_filesystem = false;
	for (const auto &item : std::filesystem::directory_iterator{std::filesystem::path{std::string_view{directory}}}) {
		by_filesystem = by_filesystem || item.path().native().ends_with("/" + std::string{detail::NAME});
	}
	detail::check("std::filesystem: the whole name", by_filesystem);

	detail::check("remove the file", unlink(path.c_str()) == 0);	// (the directory stays: fs can't remove one)
	qos::runtime::println("pathtest: {} failed", detail::failed);
	return detail::failed;
}
