#pragma once
// What the tests of Src/modules/fs/ext4 share: an image in memory as its
// device, and checks that count
#include "ext4/ext4_volume.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace ext4_image {

namespace ext4 = fs::ext4;

inline int checks = 0;
inline int failed = 0;

inline bool check(const bool ok, const std::string &what)
{
	++checks;
	if (!ok) {
		++failed;
		std::printf("FAILED: %s\n", what.c_str());
	}
	return ok;
}

inline std::vector<char> load(const std::string &path)
{
	std::vector<char> bytes(std::filesystem::file_size(path));
	std::ifstream{path, std::ios::binary}.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
	return bytes;
}

// Blocks of zeros left out: a sparse file
inline void save(const std::string &path, const std::vector<char> &bytes)
{
	constexpr std::size_t PIECE = 65536;
	static const std::vector<char> zeros(PIECE);
	{
		std::ofstream out{path, std::ios::binary | std::ios::trunc};
		for (std::size_t at = 0; at < bytes.size(); at += PIECE) {
			const auto size = std::min(PIECE, bytes.size() - at);
			if (std::memcmp(bytes.data() + at, zeros.data(), size) != 0) {
				out.seekp(static_cast<std::streamoff>(at));
				out.write(bytes.data() + at, static_cast<std::streamsize>(size));
			}
		}
	}
	std::filesystem::resize_file(path, bytes.size());
}

class Image final : public ext4::Device {
public:
	struct Write {
		std::size_t at;
		std::vector<char> data;
		bool is_flush;
	};

	explicit Image(std::vector<char> bytes) : bytes{std::move(bytes)} {}
	std::uint64_t sectors() const { return bytes.size() / 512; }
	bool read(const std::uint64_t sector, const std::span<std::byte> out) override
	{
		if (!fits(sector, out.size())) {
			return false;
		}
		std::memcpy(out.data(), bytes.data() + sector * 512, out.size());
		return true;
	}
	bool write(const std::uint64_t sector, const std::span<const std::byte> data) override
	{
		if (is_read_only) {
			std::puts("FAILED: the reader wrote");
			std::exit(1);
		}
		if (!fits(sector, data.size()) || (writes_left != 0 && --writes_left == 0)) {
			return false;
		}
		const auto *const from = reinterpret_cast<const char *>(data.data());
		std::memcpy(bytes.data() + sector * 512, from, data.size());
		if (is_recording) {
			writes.push_back({sector * 512, {from, from + data.size()}, false});
		}
		return true;
	}
	bool flush() override
	{
		if (is_recording) {
			writes.push_back({0, {}, true});
		}
		return true;
	}

	std::vector<char> bytes;
	bool is_read_only = false;
	bool is_recording = false;
	std::vector<Write> writes;
	std::size_t writes_left = 0;	// the last of them fails; 0: none does

private:
	bool fits(const std::uint64_t sector, const std::size_t size) const
	{
		return size % 512 == 0 && sector <= sectors() && size / 512 <= sectors() - sector;
	}
};

inline ext4::Refusal open(ext4::Volume &volume, Image &image)
{
	return volume.open(image, image.sectors(), !image.is_read_only);
}

inline std::map<std::string, ext4::Node> entries_of(ext4::Volume &volume, const ext4::Node &directory)
{
	std::map<std::string, ext4::Node> entries;
	ext4::Position position;
	ext4::Node node;
	std::string name;
	std::string again;
	for (std::uint32_t index = 0; volume.entry(directory, index, position, node, name); ++index) {
		if (!volume.entry(directory, index, position, node, again) || again != name) {
			entries.emplace("another name the second time: " + name, node);
		}
		entries.emplace(name, node);
	}
	return entries;
}

} // namespace ext4_image
