#pragma once

// MD5 through libcrypto: what dpkg keeps of a package's files. Only to
// see whether a file changed since (a download is checked by SHA-256)

#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace pkg::ubuntu {

class Md5 {
public:
	Md5();
	~Md5();
	Md5(const Md5 &) = delete;
	Md5 &operator=(const Md5 &) = delete;

	void add(std::span<const std::byte> bytes);
	// In lowercase hex; "" if libcrypto failed. The object can't be used afterwards
	std::string finish();

private:
	struct Context;
	std::unique_ptr<Context> context_;
};

// Of the file at path (from the root); "" if it can't be read
std::string md5_of_file(std::string_view path);

} // namespace pkg::ubuntu
