// The program layer (program_layer.h): every program's links in one list,
// under a lock of the layer's own, made at the first mount (a module runs
// no global constructors). attach() asks QKernel's module programs for the
// program's path (programs::info) before it takes the lock.
#include "program_layer.h"

#include "qos/memory.h"
#include "qos/spinlock.h"
#include "qos/modules/programs.h"

#include <algorithm>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fs::layers::program::detail {

using namespace std::literals;

constexpr std::string_view SELF = "self";

struct Link {
	std::uint32_t program;
	std::string name;	// in self: "exe"
	std::string target;	// "/bin/ls"
};

// The path of a running program ("bin/ls"), empty if it isn't one
std::string path_of(const std::uint32_t program)
{
	const auto places = programs::places();
	for (std::uint32_t index = 0; index < places; ++index) {
		programs::Info info{};
		if (programs::info(index, info) && info.number == program && info.state == programs::INFO_RUNNING) {
			return std::string{info.name_view()};
		}
	}
	return {};
}

// The name of a link in self ("self/exe" -> "exe"), empty if path isn't
// one of those
std::string_view link_name(const std::string_view path)
{
	if (!path.starts_with(SELF) || path.size() <= SELF.size() + 1 || path[SELF.size()] != '/') {
		return {};
	}
	return path.substr(SELF.size() + 1);
}

class ProgramLayer final : public Layer {
public:
	constexpr ProgramLayer() = default;

	bool status(const std::uint32_t program, const std::string_view path, Listed &entry) override
	{
		if (path.empty() || path == SELF) {
			entry = entry_named(path.empty() ? std::string_view{} : SELF, Type::DIRECTORY, NO_SIZE);
			return true;
		}
		const qos::SpinLock::Hold hold{lock_};
		const auto *link = find(program, link_name(path));
		if (link == nullptr) {
			return false;
		}
		entry = entry_named(link->name, Type::LINK, static_cast<std::uint32_t>(link->target.size()));
		return true;
	}

	std::uint32_t read(std::uint32_t, std::string_view, std::uint32_t, std::span<char>) override { return NO_SIZE; }
	std::uint32_t write(std::uint32_t, std::string_view, std::uint32_t, std::span<const char>) override
	{
		return NO_SIZE;
	}
	bool create(std::uint32_t, std::string_view) override { return false; }
	bool make_directory(std::uint32_t, std::string_view) override { return false; }
	bool remove(std::uint32_t, std::string_view) override { return false; }
	bool rename(std::uint32_t, std::string_view, std::string_view) override { return false; }

	bool entry(const std::uint32_t program, const std::string_view directory, const std::uint32_t index,
		Listed &entry) override
	{
		if (directory.empty()) {
			if (index != 0) {
				return false;
			}
			entry = entry_named(SELF, Type::DIRECTORY, NO_SIZE);
			return true;
		}
		if (directory != SELF) {
			return false;
		}
		const qos::SpinLock::Hold hold{lock_};
		if (links_ == nullptr) {
			return false;
		}
		std::uint32_t seen = 0;
		for (const auto &link : *links_) {
			if (link.program == program && seen++ == index) {
				entry = entry_named(link.name, Type::LINK, static_cast<std::uint32_t>(link.target.size()));
				return true;
			}
		}
		return false;
	}

	std::uint32_t target(const std::uint32_t program, const std::string_view path, const std::span<char> out) override
	{
		const qos::SpinLock::Hold hold{lock_};
		const auto *link = find(program, link_name(path));
		if (link == nullptr) {
			return NO_SIZE;
		}
		memcpy(out.data(), link->target.data(), std::min(out.size(), link->target.size()));
		return static_cast<std::uint32_t>(link->target.size());
	}

	bool attach(const std::uint32_t program) override
	{
		const auto path = path_of(program);
		if (path.empty()) {
			return false;
		}
		const qos::SpinLock::Hold hold{lock_};
		if (links_ == nullptr) {
			links_ = new std::vector<Link>;
		}
		links_->push_back(Link{program, "exe", "/" + path});
		return true;
	}

	bool truncate(std::uint32_t, std::string_view, std::uint32_t) override
	{
		return false;	// stores nothing
	}

	bool set_flags(const std::uint32_t program, const std::string_view path, const std::uint32_t flags) override
	{
		return same_flags(*this, program, path, flags);	// keeps none
	}

	bool space(std::uint32_t, Space &space) override
	{
		space = Space{VolumeKind::PROGRAM, 1, 0, 0};	// nothing stored
		return true;
	}

	void forget(const std::uint32_t program) override
	{
		const qos::SpinLock::Hold hold{lock_};
		if (links_ != nullptr) {
			std::erase_if(*links_, [program](const Link &link) { return link.program == program; });
		}
	}

private:
	// The lock is held
	const Link *find(const std::uint32_t program, const std::string_view name) const
	{
		if (links_ == nullptr || name.empty()) {
			return nullptr;
		}
		const auto found = std::ranges::find_if(*links_,
			[program, name](const Link &link) { return link.program == program && link.name == name; });
		return found == links_->end() ? nullptr : &*found;
	}

	qos::SpinLock lock_;
	std::vector<Link> *links_ = nullptr;	// made at the first mount, never freed
};

constinit ProgramLayer layer;

} // namespace fs::layers::program::detail

namespace fs::layers {

Layer &program_layer()
{
	return program::detail::layer;
}

} // namespace fs::layers
