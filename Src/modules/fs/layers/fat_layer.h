#pragma once
// A FAT volume as a layer of the module fs (fat_layer.cpp): the data
// partition, mounted at data for every program (mounts::mount_for_everyone),
// and the partitions of etc/mounts.conf and sbin/mount (volume_mounts.h),
// each with a layer of its own. The same files for every program;
// executable as QOS marks it in the alias (fat::EXECUTABLE_EXTENSION,
// intentionally off-spec). A read-only one refuses every change.
#include "fat/fat_volume.h"
#include "layers/layer.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace fs::layers {

class FatLayer final : public Layer {
public:
	// point: its mount point, for fs's log
	FatLayer(fat::Volume &volume, std::string_view point, bool is_read_only);
	~FatLayer() = default;

	bool status(std::uint32_t program, std::string_view path, Listed &entry) override;
	std::uint32_t read(std::uint32_t program, std::string_view path, std::uint32_t offset, std::span<char> buffer) override;
	std::uint32_t write(std::uint32_t program, std::string_view path, std::uint32_t offset,
		std::span<const char> data) override;
	bool create(std::uint32_t program, std::string_view path) override;
	bool make_directory(std::uint32_t program, std::string_view path) override;
	bool truncate(std::uint32_t program, std::string_view path, std::uint32_t size) override;
	bool remove(std::uint32_t program, std::string_view path) override;
	bool rename(std::uint32_t program, std::string_view from, std::string_view to) override;
	bool entry(std::uint32_t program, std::string_view directory, std::uint32_t index, Listed &entry) override;
	std::uint32_t target(std::uint32_t program, std::string_view path, std::span<char> out) override;
	bool space(std::uint32_t program, Space &space) override;
	bool set_flags(std::uint32_t program, std::string_view path, std::uint32_t flags) override;
	bool attach(std::uint32_t program) override;
	void forget(std::uint32_t program) override;
	// links::VOLUME_LINKS_FILE at the volume's root; written to a new file
	// first, then renamed over it
	bool keeps_links() const override;
	std::optional<std::string> read_links() override;
	bool write_links(std::string_view text) override;

private:
	// "fs: create in backup PATH: done"
	void log_call(std::string_view what, std::string_view path, std::string_view to, bool done);

	fat::Volume *volume_;
	std::string call_name_;
	bool is_read_only_;
};

// The data partition's layer, serving volume from now on (one, made again
// by each call)
Layer &fat_layer(fat::Volume &volume);

} // namespace fs::layers
