// The lock table (locks.h). An entry is one owner's lock on one range of
// one file; an owner's entries on a file never overlap (a new lock replaces
// its own where it overlaps). Entries are kept once made and used again
// (is_used): taking one out frees nothing, putting one in swaps the file's
// name in, so the table's lock is never held while memory is allocated or
// given back.
#include "locks.h"

#include "disk.h"
#include "links.h"
#include "listed.h"
#include "mounts.h"
#include "layers/device_layer.h"
#include "layers/memory_layer.h"
#include "layers/program_layer.h"

#include "qos/spinlock.h"
#include "qos/modules/events.h"
#include "qos/modules/threads.h"
#include "qos/modules/uptime.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fs::locks::detail {

constexpr std::uint64_t NO_END = 0xFFFFFFFFFFFFFFFF;	// Range::end of one to the end
constexpr char MEMORY_MARK = '\x01';	// starts the names of files in the memory layer: no path does

// Bytes first up to end (not included)
struct Range {
	std::uint64_t first;
	std::uint64_t end;
};

struct Held {
	std::string file;	// kept when the entry isn't used, until it is again
	bool is_used = false;
	std::uint32_t key = 0;
	std::uint32_t program = 0;
	std::uint64_t owner = 0;
	Range range{};
	LockKind kind = LockKind::SHARED;

	bool is_owned_by(const std::uint32_t by, const std::uint64_t id) const { return program == by && owner == id; }
	bool overlaps(const Range other) const { return range.first < other.end && other.first < range.end; }
};

// A flow in wait() for a file's locks to be let go of
struct Waiting {
	std::uint32_t program;
	std::uint32_t thread;
	std::uint32_t key;
};

constinit qos::SpinLock table_lock;	// table and waiting
std::vector<Held> *table = nullptr;	// made by start()
std::vector<Waiting> *waiting = nullptr;	// made by start()
std::uint32_t topic = events::NONE;

std::optional<Range> range_of(const LockRequest &request)
{
	if (request.length == TO_THE_END) {
		return Range{request.start, NO_END};
	}
	if (request.length > NO_END - request.start) {
		return std::nullopt;
	}
	return Range{request.start, request.start + request.length};
}

// FNV-1a; never events::ANY
std::uint32_t key_of(const std::string_view file)
{
	std::uint32_t hash = 2166136261u;
	for (const char c : file) {
		hash = (hash ^ static_cast<std::uint8_t>(c)) * 16777619u;
	}
	return hash == events::ANY ? 0 : hash;
}

void append_number(std::string &text, std::uint32_t number)
{
	char digits[10];
	std::size_t count = 0;
	do {
		digits[count++] = static_cast<char>('0' + number % 10);
		number /= 10;
	} while (number != 0);
	while (count != 0) {
		text += digits[--count];
	}
}

// path's parts joined by '/', without empty ones and ".", ".." taking away
// the one before it, in lower case
std::string normalised(const std::string_view path)
{
	std::string result;
	result.reserve(path.size());
	std::size_t at = 0;
	while (at <= path.size()) {
		const auto slash = std::min(path.find('/', at), path.size());
		const auto part = path.substr(at, slash - at);
		at = slash + 1;
		if (part.empty() || part == ".") {
			continue;
		}
		if (part == "..") {
			const auto before = result.rfind('/');
			result.resize(before == std::string::npos ? 0 : before);
			continue;
		}
		if (!result.empty()) {
			result += '/';
		}
		for (const char c : part) {
			result += c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
		}
	}
	return result;
}

// Room in the table for more entries than it has now, made without the
// lock (the old storage goes after it); checked again under the lock by
// the caller, as another flow may have taken it meanwhile
void make_room(const std::size_t more)
{
	for (;;) {
		std::size_t needed = 0;
		{
			const qos::SpinLock::Hold hold{table_lock};
			needed = table->size() + more;
			if (table->capacity() >= needed) {
				return;
			}
		}
		std::vector<Held> bigger;
		bigger.reserve(needed * 2);
		const qos::SpinLock::Hold hold{table_lock};
		if (table->capacity() < needed && table->size() <= bigger.capacity()) {
			for (auto &held : *table) {
				bigger.push_back(std::move(held));	// in its room, names moved: nothing allocated
			}
			table->swap(bigger);
		}
	}
}

bool has_room(const std::size_t more)
{
	return table->capacity() - table->size() >= more;
}

// Room for one more waiting flow, as make_room
void make_waiting_room()
{
	for (;;) {
		std::size_t needed = 0;
		{
			const qos::SpinLock::Hold hold{table_lock};
			needed = waiting->size() + 1;
			if (waiting->capacity() >= needed) {
				return;
			}
		}
		std::vector<Waiting> bigger;
		bigger.reserve(needed * 2);
		const qos::SpinLock::Hold hold{table_lock};
		if (waiting->capacity() < needed && waiting->size() <= bigger.capacity()) {
			bigger.assign(waiting->begin(), waiting->end());	// in its room: nothing allocated
			waiting->swap(bigger);
		}
	}
}

// The flows waiting for locks on the file with key woken (the lock held;
// waking doesn't wait)
void wake_waiting(const std::uint32_t key)
{
	for (const auto &flow : *waiting) {
		if (flow.key == key) {
			static_cast<void>(threads::wake(flow.program, flow.thread));
		}
	}
}

// Another owner's lock that conflicts with kind on range of file (the lock
// held); nullptr if none
const Held *in_the_way(const std::uint32_t program, const std::uint64_t owner, const std::string &file, const Range range,
	const LockKind kind)
{
	for (const auto &held : *table) {
		if (held.is_used && !held.is_owned_by(program, owner) && held.overlaps(range)
			&& (held.kind == LockKind::EXCLUSIVE || kind == LockKind::EXCLUSIVE) && held.file == file) {
			return &held;
		}
	}
	return nullptr;
}

void describe(const Held &held, LockAnswer &answer)
{
	answer.program = held.program;
	answer.start = held.range.first;
	answer.length = held.range.end == NO_END ? TO_THE_END : held.range.end - held.range.first;
	answer.kind = held.kind;
}

// A new entry (the lock held, room made): an unused one taken again, its
// old name swapped into name (given back by the caller after the lock)
void put(Held &&made, std::string &name)
{
	const auto unused = std::ranges::find_if(*table, [](const Held &held) { return !held.is_used; });
	if (unused == table->end()) {
		made.file = std::move(name);
		table->push_back(std::move(made));
		return;
	}
	unused->file.swap(name);
	unused->is_used = true;
	unused->key = made.key;
	unused->program = made.program;
	unused->owner = made.owner;
	unused->range = made.range;
	unused->kind = made.kind;
}

// The owner's locks on file replaced by kind on range (the lock held, room
// for two more made); names: two copies of file for new entries. Whether
// other owners may now get something they couldn't (unlocked, made shared).
bool replace(const std::uint32_t program, const std::uint64_t owner, const std::string &file, const std::uint32_t key,
	const Range range, const LockKind kind, std::string (&names)[2])
{
	Range merged = range;
	bool is_freed = false;
	std::optional<Held> right_part;	// of a lock that range lies inside
	for (auto &held : *table) {
		if (!held.is_used || !held.is_owned_by(program, owner) || held.file != file) {
			continue;
		}
		const bool is_touching = held.range.first <= range.end && range.first <= held.range.end;
		if (held.kind == kind && is_touching) {
			merged.first = std::min(merged.first, held.range.first);
			merged.end = std::max(merged.end, held.range.end);
			held.is_used = false;
			continue;
		}
		if (!held.overlaps(range)) {
			continue;
		}
		is_freed = is_freed || kind != LockKind::EXCLUSIVE;
		const bool keeps_left = held.range.first < range.first;
		const bool keeps_right = held.range.end > range.end;
		if (keeps_right && keeps_left) {
			right_part = Held{{}, true, key, program, owner, Range{range.end, held.range.end}, held.kind};
		}
		if (keeps_left) {
			held.range.end = range.first;
		} else if (keeps_right) {
			held.range.first = range.end;
		} else {
			held.is_used = false;
		}
	}
	if (right_part) {
		put(std::move(*right_part), names[0]);
	}
	if (kind != LockKind::UNLOCK) {
		put(Held{{}, true, key, program, owner, merged, kind}, names[1]);
	}
	return is_freed;
}

// Waiters on file told that locks went
void tell(const std::uint32_t key)
{
	if (topic != events::NONE) {
		static_cast<void>(events::publish(events::Event{topic, LOCKS_RELEASED, key, 0, {0, 0}}));
	}
}

// The locks that match taken out (holding the lock), the keys of their files
// into keys (room made for every entry); how many
template <typename Matches>
std::uint32_t take_out(std::vector<std::uint32_t> &keys, const Matches &matches)
{
	for (;;) {
		std::size_t needed = 0;
		{
			const qos::SpinLock::Hold hold{table_lock};
			needed = table->size();
			if (keys.capacity() >= needed) {
				std::uint32_t count = 0;
				for (auto &held : *table) {
					if (held.is_used && matches(held)) {
						held.is_used = false;
						keys.push_back(held.key);
						wake_waiting(held.key);
						++count;
					}
				}
				return count;
			}
		}
		keys.reserve(needed);
	}
}

// Every file's waiters told once
void tell_all(std::vector<std::uint32_t> &keys)
{
	std::ranges::sort(keys);
	const auto [first, last] = std::ranges::unique(keys);
	keys.erase(first, last);
	for (const auto key : keys) {
		tell(key);
	}
}

} // namespace fs::locks::detail

namespace fs::locks {

bool start()
{
	detail::table = new std::vector<detail::Held>;
	detail::waiting = new std::vector<detail::Waiting>;
	detail::topic = events::create_topic(LOCKS_TOPIC, events::MERGE);
	return detail::topic != events::NONE;
}

std::optional<std::string> file_of(const std::string_view given)
{
	const links::Followed followed{given, links::Last::FOLLOW};
	const auto path = followed.path();
	Listed entry;
	if (const auto mounted = mounts::of_caller(path)) {
		auto *const layer = mounted->layer;
		if (layer == &layers::program_layer() || layer == &layers::device_layer()
			|| !layer->status(mounted->program, mounted->relative, entry) || entry.type != Type::REGULAR) {
			return std::nullopt;
		}
		if (layer == &layers::memory_layer()) {	// the holder's own file: a copy of a program shares it
			std::string name{detail::MEMORY_MARK};
			detail::append_number(name, mounted->program);
			name += '/';
			name += detail::normalised(mounted->relative);
			return name;
		}
		return detail::normalised(path);	// a mount of every program: the same file for all
	}
	if (!disk::status(path, entry) || entry.type != Type::REGULAR) {
		return std::nullopt;
	}
	return detail::normalised(path);
}

LockResult lock(const std::uint32_t program, const std::string &file, const LockRequest &request, LockAnswer &answer)
{
	answer = LockAnswer{};
	answer.key = detail::key_of(file);
	const auto range = detail::range_of(request);
	if (!range || request.kind > LockKind::UNLOCK) {
		return LockResult::BAD_REQUEST;
	}
	std::string names[2] = {file, file};	// for new entries, made before the lock; what is left goes after it
	bool is_freed = false;
	for (;;) {
		detail::make_room(2);
		const qos::SpinLock::Hold hold{detail::table_lock};
		if (!detail::has_room(2)) {
			continue;
		}
		if (request.kind != LockKind::UNLOCK) {
			if (const auto *const other = detail::in_the_way(program, request.owner, file, *range, request.kind)) {
				detail::describe(*other, answer);
				return LockResult::BUSY;
			}
		}
		is_freed = detail::replace(program, request.owner, file, answer.key, *range, request.kind, names);
		if (is_freed) {
			detail::wake_waiting(answer.key);
		}
		break;
	}
	if (is_freed) {
		detail::tell(answer.key);
	}
	return LockResult::DONE;
}

LockResult wait(const std::uint32_t program, const std::string &file, const LockRequest &request, LockAnswer &answer,
	const std::uint32_t timeout_ms)
{
	constexpr std::uint32_t LONGEST_MS = 4000000;	// in microseconds still a 32-bit number
	const auto thread = threads::self();
	const auto start = uptime::milliseconds();
	for (;;) {
		const auto result = lock(program, file, request, answer);
		const auto waited = uptime::milliseconds() - start;
		if (result != LockResult::BUSY || timeout_ms == 0 || (timeout_ms != ::sockets::NO_TIME_LIMIT && waited >= timeout_ms)) {
			return result;
		}
		detail::make_waiting_room();
		if (!threads::prepare_wake()) {
			uptime::nap(1000);	// no flow to block (the program ends, or no room): tried again
			continue;
		}
		bool is_waiting = false;
		{
			const qos::SpinLock::Hold hold{detail::table_lock};
			if (detail::waiting->capacity() > detail::waiting->size()) {
				detail::waiting->push_back({program, thread, answer.key});
				// a lock let go of since lock() looked isn't missed
				is_waiting = detail::in_the_way(program, request.owner, file, *detail::range_of(request), request.kind) != nullptr;
			}
		}
		if (is_waiting) {
			const auto left = timeout_ms == ::sockets::NO_TIME_LIMIT ? 0 : timeout_ms - waited;
			static_cast<void>(threads::wait_for_wake(std::min(left, LONGEST_MS) * 1000));	// 0: no limit
		} else {
			threads::cancel_wake();
		}
		const qos::SpinLock::Hold hold{detail::table_lock};
		std::erase_if(*detail::waiting, [&](const detail::Waiting &flow) { return flow.program == program && flow.thread == thread; });
	}
}

LockResult test(const std::uint32_t program, const std::string &file, const LockRequest &request, LockAnswer &answer)
{
	answer = LockAnswer{};
	answer.key = detail::key_of(file);
	const auto range = detail::range_of(request);
	if (!range || request.kind > LockKind::EXCLUSIVE) {
		return LockResult::BAD_REQUEST;
	}
	const qos::SpinLock::Hold hold{detail::table_lock};
	if (const auto *const other = detail::in_the_way(program, request.owner, file, *range, request.kind)) {
		detail::describe(*other, answer);
		return LockResult::BUSY;
	}
	return LockResult::DONE;
}

std::uint32_t release(const std::uint32_t program, const std::optional<std::string> &file, const std::uint64_t owner)
{
	std::vector<std::uint32_t> keys;
	const auto count = detail::take_out(keys, [&](const detail::Held &held) {
		return held.program == program && (owner == EVERY_OWNER || held.owner == owner) && (!file || held.file == *file);
	});
	detail::tell_all(keys);
	return count;
}

void forget(const std::uint32_t program)
{
	std::vector<std::uint32_t> keys;
	detail::take_out(keys, [program](const detail::Held &held) { return held.program == program; });
	detail::tell_all(keys);
}

} // namespace fs::locks
