// A FAT volume as a layer of the module fs (fat_layer.h)
#include "layers/fat_layer.h"

#include "call_log.h"
#include "fat/fat_files.h"
#include "layers/layer.h"
#include "links.h"

#include "qos/modules/fs.h"

#include <cstdint>
#include <new>
#include <span>
#include <string>
#include <string_view>

namespace fs::layers {

FatLayer::FatLayer(fat::Volume &volume, const std::string_view point, const bool is_read_only)
	: volume_{&volume}, call_name_{point}, is_read_only_{is_read_only}
{
}

bool FatLayer::status(std::uint32_t, const std::string_view path, Listed &entry)
{
	return fat_files::status(*volume_, path, entry);
}

std::uint32_t FatLayer::read(std::uint32_t, const std::string_view path, const std::uint32_t offset, const std::span<char> buffer)
{
	return fat_files::read(*volume_, path, offset, buffer);
}

std::uint32_t FatLayer::write(std::uint32_t, const std::string_view path, const std::uint32_t offset,
	const std::span<const char> data)
{
	return is_read_only_ ? NO_SIZE : fat_files::write(*volume_, path, offset, data);
}

bool FatLayer::create(std::uint32_t, const std::string_view path)
{
	const bool done = !is_read_only_ && volume_->create(path);
	log_call("create in ", path, {}, done);
	return done;
}

bool FatLayer::make_directory(std::uint32_t, const std::string_view path)
{
	const bool done = !is_read_only_ && volume_->make_directory(path);
	log_call("make_directory in ", path, {}, done);
	return done;
}

bool FatLayer::truncate(std::uint32_t, const std::string_view path, const std::uint32_t size)
{
	return !is_read_only_ && fat_files::truncate(*volume_, path, size);
}

bool FatLayer::remove(std::uint32_t, const std::string_view path)
{
	const bool done = !is_read_only_ && volume_->remove(path);
	log_call("remove in ", path, {}, done);
	return done;
}

bool FatLayer::rename(std::uint32_t, const std::string_view from, const std::string_view to)
{
	const bool done = !is_read_only_ && volume_->rename(from, to);
	log_call("rename in ", from, to, done);
	return done;
}

bool FatLayer::entry(std::uint32_t, const std::string_view directory, const std::uint32_t index, Listed &entry)
{
	if (!directory.empty()) {
		return fat_files::entry(*volume_, directory, index, entry);
	}
	// the root: without the links' file, which only fs reads and writes
	std::uint32_t shown = 0;
	for (std::uint32_t at = 0; fat_files::entry(*volume_, directory, at, entry); ++at) {
		if (std::string_view{entry.name}.starts_with(links::VOLUME_LINKS_FILE)) {
			continue;
		}
		if (shown++ == index) {
			return true;
		}
	}
	return false;
}

bool FatLayer::keeps_links() const
{
	return true;
}

std::optional<std::string> FatLayer::read_links()
{
	Listed entry;
	if (!fat_files::status(*volume_, links::VOLUME_LINKS_FILE, entry) || entry.type != Type::REGULAR) {
		return std::nullopt;
	}
	std::string text(entry.size, '\0');
	std::uint32_t done = 0;
	while (done < entry.size) {
		const auto got = fat_files::read(*volume_, links::VOLUME_LINKS_FILE, done, std::span<char>{text}.subspan(done));
		if (got == 0 || got == NO_SIZE) {
			return std::nullopt;
		}
		done += got;
	}
	return text;
}

bool FatLayer::write_links(const std::string_view text)
{
	if (is_read_only_) {
		return false;
	}
	std::string fresh{links::VOLUME_LINKS_FILE};
	fresh += ".new";
	Listed entry;
	if (fat_files::status(*volume_, fresh, entry) && !volume_->remove(fresh)) {
		return false;
	}
	if (!volume_->create(fresh)) {
		return false;
	}
	for (std::uint32_t done = 0; done < text.size();) {
		const auto written = fat_files::write(*volume_, fresh, done, std::span<const char>{text.substr(done)});
		if (written == 0 || written == NO_SIZE) {
			static_cast<void>(volume_->remove(fresh));
			return false;
		}
		done += written;
	}
	if (!volume_->rename(fresh, links::VOLUME_LINKS_FILE)) {
		static_cast<void>(volume_->remove(fresh));
		return false;
	}
	return true;
}

std::uint32_t FatLayer::target(std::uint32_t, std::string_view, std::span<char>)
{
	return NO_SIZE;	// FAT has no links
}

bool FatLayer::space(std::uint32_t, Space &space)
{
	return fat_files::space(*volume_, space);
}

bool FatLayer::set_flags(std::uint32_t program, const std::string_view path, const std::uint32_t flags)
{
	const bool done = is_read_only_ ? same_flags(*this, program, path, flags) : fat_files::set_flags(*volume_, path, flags);
	log_call((flags & EXECUTABLE) != 0 ? "set executable in " : "set not executable in ", path, {}, done);
	return done;
}

bool FatLayer::attach(std::uint32_t)
{
	return true;
}

void FatLayer::forget(std::uint32_t)
{
}

void FatLayer::log_call(const std::string_view what, const std::string_view path, const std::string_view to, const bool done)
{
	std::string call{what};
	call += call_name_;
	call_log::call(call, path, to, done ? "done" : "failed");
}

} // namespace fs::layers

namespace fs::layers::detail {

alignas(FatLayer) unsigned char data_layer_storage[sizeof(FatLayer)];

} // namespace fs::layers::detail

namespace fs::layers {

Layer &fat_layer(fat::Volume &volume)
{
	return *new (detail::data_layer_storage) FatLayer{volume, "data", false};
}

} // namespace fs::layers
