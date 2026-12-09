// The mount table (mounts.h): SLOTS entries of program, layer and mount
// point, under a lock of its own, held only to look up, add or remove;
// layers are asked after it is let go. mounted counts the entries in use,
// so that while nobody has mounted anything a lookup takes no lock. The
// mailbox for programs::TOPIC is made at the first mount (fs is loaded
// before programs run).
#include "mounts.h"

#include "device_layer.h"
#include "memory_layer.h"
#include "program_layer.h"

#include "qos/memory.h"
#include "qos/spinlock.h"
#include "qos/text_line.h"
#include "qos/modules/debug.h"
#include "qos/modules/events.h"
#include "qos/modules/programs.h"

#include <atomic>
#include <cstdint>
#include <optional>
#include <string_view>

namespace fs::mounts::detail {

struct Mount {
	std::uint32_t program = programs::NONE;	// NONE: a free slot
	fs::Layer kind = fs::Layer::MEMORY;
	layers::Layer *layer = nullptr;
	std::uint32_t point_length = 0;
	char point[POINT_LIMIT] = {};

	std::string_view point_view() const { return {point, point_length}; }
};

// A mount of every program (mount_for_everyone)
struct EveryonesMount {
	layers::Layer *layer = nullptr;	// nullptr: a free slot
	std::uint32_t point_length = 0;
	char point[POINT_LIMIT] = {};

	std::string_view point_view() const { return {point, point_length}; }
};

constinit qos::SpinLock table_lock;	// table and everyones
constinit Mount table[SLOTS];
constinit EveryonesMount everyones[FOR_EVERYONE];
constinit std::atomic<std::uint32_t> mounted{0};

constinit qos::SpinLock mailbox_lock;
std::uint32_t ended_mailbox = events::NONE;	// programs::TOPIC, from the first mount

// The layer of that kind; nullptr if there is none
layers::Layer *layer_of(const fs::Layer kind)
{
	switch (kind) {
	case fs::Layer::MEMORY: return &layers::memory_layer();
	case fs::Layer::PROGRAM: return &layers::program_layer();
	case fs::Layer::DEVICES: return &layers::device_layer();
	}
	return nullptr;
}

// A mount point: one name, no '/', at most POINT_LIMIT bytes
bool is_point(const std::string_view point)
{
	return !point.empty() && point.size() <= POINT_LIMIT && point.find('/') == std::string_view::npos;
}

// Whether path is point or below it; the rest after "point/" into relative
bool is_under(const std::string_view path, const std::string_view point, std::string_view &relative)
{
	if (!path.starts_with(point) || (path.size() > point.size() && path[point.size()] != '/')) {
		return false;
	}
	relative = path.size() == point.size() ? std::string_view{} : path.substr(point.size() + 1);
	return true;
}

// Subscribed to programs::TOPIC, once
bool watch_endings()
{
	const qos::SpinLock::Hold hold{mailbox_lock};
	if (ended_mailbox != events::NONE) {
		return true;
	}
	const auto mailbox = events::new_mailbox();
	if (mailbox == events::NONE
		|| events::subscribe(mailbox, events::find_topic(programs::TOPIC), events::ANY) == events::NONE) {
		return false;
	}
	ended_mailbox = mailbox;
	return true;
}

// Every mount of program taken out of the table, then its layers told
// (each layer once per program: mount() allows it once)
void drop_program(const std::uint32_t program)
{
	layers::Layer *dropped[PER_PROGRAM] = {};
	std::uint32_t count = 0;
	{
		const qos::SpinLock::Hold hold{table_lock};
		for (auto &mount : table) {
			if (mount.program == program && program != programs::NONE) {
				dropped[count++] = mount.layer;
				mount = Mount{};
				mounted.fetch_sub(1, std::memory_order_relaxed);
			}
		}
	}
	for (std::uint32_t i = 0; i < count; ++i) {
		dropped[i]->forget(program);
	}
	if (count != 0) {
		qos::TextLine line;
		debug::log(line.add("fs: program ").add_number(program).add(" ended: ").add_number(count)
			.add(" mounts forgotten\n").view());
	}
}

} // namespace fs::mounts::detail

namespace fs::mounts {

std::optional<Found> find(const std::uint32_t program, const std::string_view path)
{
	if (detail::mounted.load(std::memory_order_relaxed) == 0) {
		return std::nullopt;
	}
	const qos::SpinLock::Hold hold{detail::table_lock};
	std::string_view relative;
	for (const auto &mount : detail::table) {
		if (mount.program == program && program != programs::NONE && detail::is_under(path, mount.point_view(), relative)) {
			return Found{mount.layer, relative};
		}
	}
	for (const auto &mount : detail::everyones) {
		if (mount.layer != nullptr && detail::is_under(path, mount.point_view(), relative)) {
			return Found{mount.layer, relative};
		}
	}
	return std::nullopt;
}

bool mount_for_everyone(const std::string_view point, layers::Layer &layer)
{
	if (!detail::is_point(point)) {
		return false;
	}
	const qos::SpinLock::Hold hold{detail::table_lock};
	detail::EveryonesMount *free = nullptr;
	for (auto &mount : detail::everyones) {
		if (mount.layer != nullptr && mount.point_view() == point) {
			return false;
		}
		if (mount.layer == nullptr && free == nullptr) {
			free = &mount;
		}
	}
	if (free == nullptr) {
		return false;
	}
	free->layer = &layer;
	free->point_length = static_cast<std::uint32_t>(point.size());
	memcpy(free->point, point.data(), point.size());
	detail::mounted.fetch_add(1, std::memory_order_relaxed);
	return true;
}

bool mount(const std::uint32_t program, const std::string_view point, const fs::Layer kind)
{
	auto *const layer = detail::layer_of(kind);
	if (program == programs::NONE || layer == nullptr || !detail::is_point(point) || !detail::watch_endings()) {
		return false;
	}
	{
		const qos::SpinLock::Hold hold{detail::table_lock};
		std::uint32_t mine = 0;
		detail::Mount *free = nullptr;
		for (const auto &mount : detail::everyones) {
			if (mount.layer != nullptr && mount.point_view() == point) {
				return false;	// every program's
			}
		}
		for (auto &mount : detail::table) {
			if (mount.program == program) {
				if (mount.point_view() == point || mount.kind == kind) {
					return false;
				}
				++mine;
			} else if (mount.program == programs::NONE && free == nullptr) {
				free = &mount;
			}
		}
		if (mine >= PER_PROGRAM || free == nullptr) {
			return false;
		}
		free->program = program;
		free->kind = kind;
		free->layer = layer;
		free->point_length = static_cast<std::uint32_t>(point.size());
		memcpy(free->point, point.data(), point.size());
		detail::mounted.fetch_add(1, std::memory_order_relaxed);
	}
	// After the table took it (the layer is mounted once per program, so it
	// holds nothing for the program yet); taken out again if it can't
	if (!layer->attach(program)) {
		const qos::SpinLock::Hold hold{detail::table_lock};
		for (auto &mount : detail::table) {
			if (mount.program == program && mount.kind == kind) {
				mount = detail::Mount{};
				detail::mounted.fetch_sub(1, std::memory_order_relaxed);
			}
		}
		return false;
	}
	return true;
}

bool unmount(const std::uint32_t program, const std::string_view point)
{
	layers::Layer *layer = nullptr;
	{
		const qos::SpinLock::Hold hold{detail::table_lock};
		for (auto &mount : detail::table) {
			if (mount.program == program && program != programs::NONE && mount.point_view() == point) {
				layer = mount.layer;
				mount = detail::Mount{};
				detail::mounted.fetch_sub(1, std::memory_order_relaxed);
				break;
			}
		}
	}
	if (layer == nullptr) {
		return false;
	}
	layer->forget(program);
	return true;
}

bool point_entry(const std::uint32_t program, const std::uint32_t index, Entry &entry)
{
	if (detail::mounted.load(std::memory_order_relaxed) == 0) {
		return false;
	}
	const qos::SpinLock::Hold hold{detail::table_lock};
	std::uint32_t seen = 0;
	for (const auto &mount : detail::table) {
		if (mount.program == program && program != programs::NONE && seen++ == index) {
			entry = layers::entry_named(mount.point_view(), Type::DIRECTORY, NO_SIZE);
			return true;
		}
	}
	for (const auto &mount : detail::everyones) {
		if (mount.layer != nullptr && seen++ == index) {
			entry = layers::entry_named(mount.point_view(), Type::DIRECTORY, NO_SIZE);
			return true;
		}
	}
	return false;
}

std::optional<Mounted> of_caller(const std::string_view path)
{
	forget_ended();
	const auto program = programs::current();
	const auto found = find(program, path);
	if (!found) {
		return std::nullopt;
	}
	return Mounted{found->layer, found->relative, program};
}

void forget_ended()
{
	if (detail::ended_mailbox == events::NONE) {
		return;
	}
	events::Event event{};
	while (events::receive(detail::ended_mailbox, event)) {
		if (event.kind == programs::ENDED) {
			detail::drop_program(static_cast<std::uint32_t>(event.key));
		}
	}
}

} // namespace fs::mounts
