#pragma once
// An ext4 volume as a layer of the module fs (ext4_layer.cpp), read only:
// every change is refused. The same files for every program. Executable: any
// of the mode's x bits; owners aren't looked at, every file is in
// GROUP_LOWEST and none is a module (Docs/Ext4.md).
#include "ext4/ext4_volume.h"
#include "layers/layer.h"

#include "qos/spinlock.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace fs::layers {

class Ext4Layer final : public Layer {
public:
	explicit Ext4Layer(ext4::Volume &volume);
	~Ext4Layer() = default;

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

private:
	ext4::Volume *volume_;
	qos::SpinLock position_lock_;
	ext4::Position position_;	// where the last listing goes on
};

} // namespace fs::layers
