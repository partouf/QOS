// A FAT volume as a layer of the module fs (fat_layer.h)
#include "layers/fat_layer.h"

#include "call_log.h"
#include "fat/fat_files.h"
#include "layers/layer.h"

#include "qos/modules/fs.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace fs::layers::detail {

class FatLayer final : public Layer {
public:
	constexpr FatLayer() = default;

	void serve(fat::Volume &volume) { volume_ = &volume; }

	bool status(std::uint32_t, const std::string_view path, Listed &entry) override
	{
		return fat_files::status(*volume_, path, entry);
	}

	std::uint32_t read(std::uint32_t, const std::string_view path, const std::uint32_t offset,
		const std::span<char> buffer) override
	{
		return fat_files::read(*volume_, path, offset, buffer);
	}

	std::uint32_t write(std::uint32_t, const std::string_view path, const std::uint32_t offset,
		const std::span<const char> data) override
	{
		return fat_files::write(*volume_, path, offset, data);
	}

	bool create(std::uint32_t, const std::string_view path) override
	{
		const bool done = volume_->create(path);
		call_log::call("create in data", path, {}, done ? "done" : "failed");
		return done;
	}

	bool make_directory(std::uint32_t, const std::string_view path) override
	{
		const bool done = volume_->make_directory(path);
		call_log::call("make_directory in data", path, {}, done ? "done" : "failed");
		return done;
	}

	bool truncate(std::uint32_t, const std::string_view path, const std::uint32_t size) override
	{
		return fat_files::truncate(*volume_, path, size);
	}

	bool remove(std::uint32_t, const std::string_view path) override
	{
		const bool done = volume_->remove(path);
		call_log::call("remove in data", path, {}, done ? "done" : "failed");
		return done;
	}

	bool rename(std::uint32_t, const std::string_view from, const std::string_view to) override
	{
		const bool done = volume_->rename(from, to);
		call_log::call("rename in data", from, to, done ? "done" : "failed");
		return done;
	}

	bool entry(std::uint32_t, const std::string_view directory, const std::uint32_t index, Listed &entry) override
	{
		return fat_files::entry(*volume_, directory, index, entry);
	}

	std::uint32_t target(std::uint32_t, std::string_view, std::span<char>) override
	{
		return NO_SIZE;	// FAT has no links
	}

	bool space(std::uint32_t, Space &space) override
	{
		return fat_files::space(*volume_, space);
	}

	bool set_flags(std::uint32_t, const std::string_view path, const std::uint32_t flags) override
	{
		const bool done = fat_files::set_flags(*volume_, path, flags);
		call_log::call((flags & EXECUTABLE) != 0 ? "set executable in data" : "set not executable in data", path, {},
			done ? "done" : "failed");
		return done;
	}

	bool attach(std::uint32_t) override
	{
		return volume_ != nullptr;
	}

	void forget(std::uint32_t) override
	{
	}

private:
	fat::Volume *volume_ = nullptr;
};

constinit FatLayer layer;

} // namespace fs::layers::detail

namespace fs::layers {

Layer &fat_layer(fat::Volume &volume)
{
	detail::layer.serve(volume);
	return detail::layer;
}

} // namespace fs::layers
