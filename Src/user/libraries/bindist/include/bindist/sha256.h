#pragma once

// SHA-256 through OpenSSL's libcrypto (lib/libcrypto.so): what the service
// gives as a file's checksum, and what package manifests list

#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace bindist {

class Sha256 {
public:
	Sha256();
	~Sha256();
	Sha256(const Sha256 &) = delete;
	Sha256 &operator=(const Sha256 &) = delete;

	// false if libcrypto failed (then finish gives "")
	bool add(std::span<const std::byte> bytes);
	bool add(std::string_view bytes);
	// The digest in lowercase hex; the object can't be used afterwards
	std::string finish();

private:
	struct Context;
	std::unique_ptr<Context> context_;
	bool is_good_;
};

// The digest of bytes in lowercase hex ("" if libcrypto failed)
std::string sha256_hex(std::string_view bytes);

} // namespace bindist
