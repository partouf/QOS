// The mount table (mounts.h): SLOTS entries of program, layer and mount
// point, under a lock of its own, held only to look up, add or remove;
// layers are asked after it is let go. mounted counts the entries in use,
// so that while nobody has mounted anything a lookup takes no lock. The
// mailbox for programs::TOPIC is made at the first mount (fs is loaded
// before programs run).
#include "mounts.h"
#include "links.h"

#include "disk.h"
#include "layers/stream_layer.h"

#include "layers/device_layer.h"
#include "layers/memory_layer.h"
#include "layers/program_layer.h"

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
#include <utility>
#include <vector>

namespace fs::mounts::detail {

struct Mount {
	std::uint32_t program = programs::NONE;	// NONE: a free slot
	// Whose files the layer gives: the program's own, or for one that is a
	// copy (inherit) those of the program it is a copy of, which both use
	std::uint32_t holder = programs::NONE;
	fs::Layer kind = fs::Layer::MEMORY;
	layers::Layer *layer = nullptr;
	std::uint32_t point_length = 0;
	char point[POINT_LIMIT] = {};

	std::string_view point_view() const { return {point, point_length}; }
};

// A mount of every program (mount_for_everyone)
struct EveryonesMount {
	layers::Layer *layer = nullptr;
	std::atomic<std::uint32_t> *users = nullptr;	// of one that can be unmounted
	std::uint32_t point_length = 0;
	char point[POINT_LIMIT] = {};

	std::string_view point_view() const { return {point, point_length}; }
};

constinit qos::SpinLock table_lock;	// table and everyones
constinit Mount table[SLOTS];
std::vector<EveryonesMount> *everyones = nullptr;	// made at the first mount_for_everyone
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

// Whether a mount still has that holder's files in layer (table_lock held)
bool is_held(const layers::Layer *layer, const std::uint32_t holder)
{
	for (const auto &mount : table) {
		if (mount.program != programs::NONE && mount.layer == layer && mount.holder == holder) {
			return true;
		}
	}
	return false;
}

// Every mount of program taken out of the table, then its layers told, if
// nobody else uses the same files (each layer once per program: mount()
// allows it once)
void drop_program(const std::uint32_t program)
{
	streams::forget_holds(program);
	struct Dropped {
		layers::Layer *layer;
		std::uint32_t holder;
	};
	Dropped dropped[PER_PROGRAM] = {};
	std::uint32_t count = 0;
	std::uint32_t mounts = 0;
	{
		const qos::SpinLock::Hold hold{table_lock};
		for (auto &mount : table) {
			if (mount.program == program && program != programs::NONE) {
				const Dropped gone{mount.layer, mount.holder};
				mount = Mount{};
				mounted.fetch_sub(1, std::memory_order_relaxed);
				++mounts;
				if (!is_held(gone.layer, gone.holder)) {
					dropped[count++] = gone;
				}
			}
		}
	}
	for (std::uint32_t i = 0; i < count; ++i) {
		dropped[i].layer->forget(dropped[i].holder);
	}
	if (mounts != 0) {
		qos::TextLine line;
		debug::log(line.add("fs: program ").add_number(program).add(" ended: ").add_number(mounts)
			.add(" mounts forgotten\n").view());
	}
}

// The mount for everyone added to the table; false if point has one
bool add_for_everyone(std::string_view point, layers::Layer &layer, std::atomic<std::uint32_t> *users);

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
			return Found{mount.layer, relative, mount.holder, InUse{}};
		}
	}
	if (detail::everyones == nullptr) {
		return std::nullopt;
	}
	for (const auto &mount : *detail::everyones) {
		if (detail::is_under(path, mount.point_view(), relative)) {
			if (mount.users != nullptr) {
				mount.users->fetch_add(1, std::memory_order_acquire);
			}
			return Found{mount.layer, relative, program, InUse{mount.users}};
		}
	}
	return std::nullopt;
}

InUse::InUse(std::atomic<std::uint32_t> *const users) : users_{users}
{
}

InUse::InUse(InUse &&other) noexcept : users_{other.users_}
{
	other.users_ = nullptr;
}

InUse::~InUse()
{
	if (users_ != nullptr) {
		users_->fetch_sub(1, std::memory_order_release);
	}
}

bool mount_for_everyone(const std::string_view point, layers::Layer &layer, std::atomic<std::uint32_t> *const users)
{
	if (!detail::is_point(point)) {
		return false;
	}
	if (!detail::add_for_everyone(point, layer, users)) {
		return false;
	}
	if (layer.keeps_links()) {
		links::add_volume(point, layer);	// its links followed from now on (read outside the table's lock)
	}
	return true;
}

bool detail::add_for_everyone(const std::string_view point, layers::Layer &layer, std::atomic<std::uint32_t> *const users)
{
	const qos::SpinLock::Hold hold{detail::table_lock};
	if (detail::everyones == nullptr) {
		detail::everyones = new std::vector<detail::EveryonesMount>;
	}
	for (const auto &mount : *detail::everyones) {
		if (mount.point_view() == point) {
			return false;
		}
	}
	detail::EveryonesMount added;
	added.layer = &layer;
	added.users = users;
	added.point_length = static_cast<std::uint32_t>(point.size());
	memcpy(added.point, point.data(), point.size());
	detail::everyones->push_back(added);
	detail::mounted.fetch_add(1, std::memory_order_relaxed);
	return true;
}

bool unmount_for_everyone(const std::string_view point, const layers::Layer &layer)
{
	std::atomic<std::uint32_t> *users = nullptr;
	{
		const qos::SpinLock::Hold hold{detail::table_lock};
		if (detail::everyones == nullptr) {
			return false;
		}
		auto &mounts = *detail::everyones;
		for (auto mount = mounts.begin(); mount != mounts.end(); ++mount) {
			if (mount->point_view() == point && mount->layer == &layer) {
				users = mount->users;
				mounts.erase(mount);
				detail::mounted.fetch_sub(1, std::memory_order_relaxed);
				break;
			}
		}
		if (users == nullptr) {
			return false;
		}
	}
	if (layer.keeps_links()) {
		links::drop_volume(point);
	}
	while (users->load(std::memory_order_acquire) != 0) {
		__builtin_ia32_pause();
	}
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
		if (detail::everyones != nullptr) {
			for (const auto &mount : *detail::everyones) {
				if (mount.point_view() == point) {
					return false;	// every program's
				}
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
		free->holder = program;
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
	std::uint32_t holder = programs::NONE;
	bool is_used = false;
	{
		const qos::SpinLock::Hold hold{detail::table_lock};
		for (auto &mount : detail::table) {
			if (mount.program == program && program != programs::NONE && mount.point_view() == point) {
				layer = mount.layer;
				holder = mount.holder;
				mount = detail::Mount{};
				detail::mounted.fetch_sub(1, std::memory_order_relaxed);
				is_used = detail::is_held(layer, holder);
				break;
			}
		}
	}
	if (layer == nullptr) {
		return false;
	}
	if (!is_used) {
		layer->forget(holder);
	}
	return true;
}

bool inherit(const std::uint32_t program, const std::uint32_t from)
{
	const qos::SpinLock::Hold hold{detail::table_lock};
	std::uint32_t wanted = 0;
	std::uint32_t free = 0;
	for (const auto &mount : detail::table) {
		wanted += mount.program == from ? 1 : 0;
		free += mount.program == programs::NONE ? 1 : 0;
	}
	if (program == programs::NONE || from == programs::NONE || wanted > free) {
		return false;
	}
	auto *slot = detail::table;
	for (std::uint32_t i = 0; i < SLOTS; ++i) {
		const auto &mount = detail::table[i];
		if (mount.program != from) {
			continue;
		}
		while (slot->program != programs::NONE) {
			++slot;
		}
		*slot = mount;
		slot->program = program;
		// proc is about the program itself, dev has no files: only the
		// memory layer's are whose they were
		slot->holder = mount.kind == fs::Layer::MEMORY ? mount.holder : program;
		detail::mounted.fetch_add(1, std::memory_order_relaxed);
	}
	return true;
}

bool point_entry(const std::uint32_t program, const std::uint32_t index, Listed &entry)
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
	if (detail::everyones == nullptr) {
		return false;
	}
	for (const auto &mount : *detail::everyones) {
		if (seen++ == index) {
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
	auto found = find(program, path);
	if (!found) {
		return std::nullopt;
	}
	return Mounted{found->layer, found->relative, found->holder, std::move(found->in_use)};
}

bool watch_endings()
{
	return detail::watch_endings();
}

void forget_ended()
{
	disk::take_table_changes();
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
