// The calls of programs with 32-bit offsets (see deprecated.h)
#include "deprecated.h"

std::uint32_t fs::read(const std::string_view path, const std::uint32_t offset, const std::span<char> buffer)
{
	return fs::read(path, std::uint64_t{offset}, buffer);
}

std::uint32_t fs::write(const std::string_view path, const std::uint32_t offset, const std::span<const char> data)
{
	return fs::write(path, std::uint64_t{offset}, data);
}

bool fs::truncate(const std::string_view path, const std::uint32_t size)
{
	return fs::truncate(path, std::uint64_t{size});
}
