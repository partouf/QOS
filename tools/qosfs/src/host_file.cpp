#include "host_file.h"

#include "error.h"

#include <cstdio>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>

namespace qosfs {

std::vector<unsigned char> read_host_file(const std::string &path)
{
	if (path == "-") {
		return std::vector<unsigned char>(std::istreambuf_iterator<char>(std::cin), std::istreambuf_iterator<char>());
	}
	std::ifstream in(path, std::ios::binary);
	if (!in) {
		throw Error(std::format("can't open {}", path));
	}
	return std::vector<unsigned char>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void write_host_file(const std::string &path, std::span<const unsigned char> data)
{
	if (path == "-") {
		if (std::fwrite(data.data(), 1, data.size(), stdout) != data.size() || std::fflush(stdout) != 0) {
			throw Error("can't write to stdout");
		}
		return;
	}
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
	if (!out) {
		throw Error(std::format("can't write {}", path));
	}
}

} // namespace qosfs
