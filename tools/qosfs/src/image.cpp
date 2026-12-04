#include "image.h"

#include "error.h"
#include "format.h"

#include <format>
#include <fstream>
#include <iterator>
#include <utility>

namespace qosfs::image::detail {

void write_file(const std::filesystem::path &path, std::span<const unsigned char> data)
{
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
	if (!out) {
		throw Error(std::format("can't write {}", path.string()));
	}
}

} // namespace qosfs::image::detail

using namespace qosfs::image::detail;

namespace qosfs {

Image::Image(std::filesystem::path path) : path_(std::move(path))
{
	std::ifstream in(path_, std::ios::binary);
	if (!in) {
		throw Error(std::format("can't open {}", path_.string()));
	}
	data_.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
	if (data_.size() % SECTOR_SIZE != 0) {
		throw Error(std::format("{}: {} bytes, not a whole number of sectors", path_.string(), data_.size()));
	}
	if (sector_count() < SECTOR_ROOT) {
		throw Error(std::format("{}: too small for a QOS file system", path_.string()));
	}
}

void Image::create(const std::filesystem::path &path, std::uint32_t sectors)
{
	write_file(path, std::vector<unsigned char>(static_cast<std::size_t>(sectors) * SECTOR_SIZE, 0));
}

std::uint32_t Image::sector_count() const
{
	return static_cast<std::uint32_t>(data_.size() / SECTOR_SIZE);
}

bool Image::contains(std::uint32_t first, std::uint32_t count) const
{
	return first != 0 && count != 0 && first + count - 1 <= sector_count();
}

std::span<const unsigned char> Image::sector(std::uint32_t number) const
{
	check(number);
	return std::span<const unsigned char>(data_).subspan((number - 1) * SECTOR_SIZE, SECTOR_SIZE);
}

std::span<unsigned char> Image::writable_sector(std::uint32_t number)
{
	check(number);
	modified_ = true;
	return std::span<unsigned char>(data_).subspan((number - 1) * SECTOR_SIZE, SECTOR_SIZE);
}

void Image::grow_to(std::uint32_t sectors)
{
	if (sectors > sector_count()) {
		data_.resize(static_cast<std::size_t>(sectors) * SECTOR_SIZE, 0);
		modified_ = true;
	}
}

void Image::save()
{
	if (modified_) {
		write_file(path_, data_);
		modified_ = false;
	}
}

void Image::check(std::uint32_t number) const
{
	if (number == 0 || number > sector_count()) {
		throw Error(std::format("sector {} is outside the image ({} sectors)", number, sector_count()));
	}
}

} // namespace qosfs
