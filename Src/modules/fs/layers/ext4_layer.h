#pragma once
// An ext4 volume as a layer of the module fs (ext4_layer.cpp). What the
// calling program may do there: by modes and owners (ext4/ext4_access.h);
// every file is in CLEARANCE_LOWEST and none is a module (Docs/Ext4.md). Changes reach the disk together, about a second after the
// first of them.
#include "ext4/ext4_change.h"
#include "ext4/ext4_reader.h"
#include "ext4/ext4_volume.h"
#include "layers/layer.h"

#include "qos/spinlock.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace fs::layers {

class Ext4Layer final : public Layer {
public:
	// For the volume mounted at point (named so in the call log)
	Ext4Layer(ext4::Volume &volume, std::string_view point, bool is_read_only);
	~Ext4Layer() = default;

	bool is_read_only() const { return is_read_only_; }
	bool commit();
	void commit_late();	// if the first change waited long enough and nobody is changing anything
	bool close();		// commit(), and the volume in good order: nobody uses it any more

	bool status(std::uint32_t program, std::string_view path, Listed &entry) override;
	std::uint32_t read(std::uint32_t program, std::string_view path, std::uint64_t offset, std::span<char> buffer) override;
	std::uint32_t write(std::uint32_t program, std::string_view path, std::uint64_t offset,
		std::span<const char> data) override;
	bool create(std::uint32_t program, std::string_view path) override;
	bool make_directory(std::uint32_t program, std::string_view path) override;
	bool truncate(std::uint32_t program, std::string_view path, std::uint64_t size) override;
	bool remove(std::uint32_t program, std::string_view path) override;
	bool rename(std::uint32_t program, std::string_view from, std::string_view to) override;
	bool entry(std::uint32_t program, std::string_view directory, std::uint32_t index, Listed &entry) override;
	std::uint32_t target(std::uint32_t program, std::string_view path, std::span<char> out) override;
	bool space(std::uint32_t program, Space &space) override;
	bool set_flags(std::uint32_t program, std::string_view path, std::uint32_t flags) override;
	AccessResult access(std::uint32_t program, std::string_view path, std::uint32_t wanted) override;
	OwnershipResult set_ownership(std::string_view path, const Ownership &wanted) override;
	std::optional<LinkOnPath> link_on(std::string_view path, bool is_last_too) override;
	LinkResult make_link(std::string_view path, std::string_view target) override;
	bool attach(std::uint32_t program) override;
	void forget(std::uint32_t program) override;

private:
	// operation(ext4::Change &) done, as part of the next commit
	template <typename Operation>
	ext4::Result change(Operation operation);
	ext4::Result make(std::string_view path, ext4::FileKind kind);
	bool commit_held();	// change_lock_ held
	bool logged(std::string_view what, std::string_view path, std::string_view to, ext4::Result result) const;

	ext4::Volume *volume_;
	std::string point_;
	bool is_read_only_;
	qos::SpinLock change_lock_;		// a change, or a commit; before the volume's own lock
	std::uint32_t changed_at_ = 0;		// uptime::milliseconds() of the first change not committed (under change_lock_)
	qos::SpinLock position_lock_;
	ext4::Position position_;	// where the last listing goes on
};

} // namespace fs::layers
