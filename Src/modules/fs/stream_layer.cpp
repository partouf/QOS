// The stream layer (stream_layer.h): a fixed table of streams. The lock is
// the table's and every stream's, held for at most PIECE bytes of copying;
// a ring is allocated before it is taken and freed after.
//
// Nobody tells the layer that a program ended: channels gives back the ends
// it counted, and whether the program that made a stream still runs is asked
// when it matters (has_name).
#include "stream_layer.h"

#include "qos/memory.h"
#include "qos/spinlock.h"
#include "qos/modules/programs.h"

#include <algorithm>
#include <cstdint>
#include <new>
#include <span>
#include <string_view>

namespace fs::streams::detail {

constexpr std::uint32_t PIECE = 16 * 1024;
static_assert(PIECE >= STREAM_PIECE);

// One side's ends: readers or writers
struct Ends {
	std::uint32_t count;
	bool had_any;
};

struct Stream {
	char *ring;		// nullptr: a free place
	std::uint32_t maker;	// the program that made it
	std::uint32_t family;
	bool is_removed;
	Ends ends[2];		// [StreamEnd]
	std::uint32_t first;	// of the bytes in the ring
	std::uint32_t used;	// how many there are
	std::uint32_t name_length;
	char name[STREAM_NAME];

	std::string_view name_view() const { return {name, name_length}; }
	Ends &of(const StreamEnd end) { return ends[static_cast<std::uint32_t>(end)]; }
};

// No member initialisers: zero, in .bss
Stream streams[MOST_STREAMS];
constinit qos::SpinLock lock;

// All below: the lock is held

// Whether something can still be led to it
bool has_name(const Stream &stream)
{
	return !stream.is_removed && programs::family(stream.maker) != programs::NONE;
}

// Whether none of these ends is there, and none will come (again)
bool is_gone(Stream &stream, const StreamEnd end)
{
	const auto &ends = stream.of(end);
	return ends.count == 0 && (ends.had_any || !has_name(stream));
}

Stream *find(const std::string_view name)
{
	const auto found = std::ranges::find_if(streams,
		[name](const Stream &stream) { return stream.ring != nullptr && stream.name_view() == name; });
	return found != std::end(streams) ? found : nullptr;
}

Stream *find_for(const std::uint32_t program, const std::string_view name)
{
	auto *const stream = find(name);
	return stream != nullptr && program != programs::NONE && stream->family == programs::family(program) ? stream : nullptr;
}

// Taken out of the table if nobody uses it any more: its ring, to be freed
// without the lock; else nullptr
char *take_if_unused(Stream &stream)
{
	if (stream.ring == nullptr || stream.ends[0].count != 0 || stream.ends[1].count != 0 || has_name(stream)) {
		return nullptr;
	}
	auto *const ring = stream.ring;
	stream = Stream{};
	return ring;
}

// The streams nobody uses any more out of the table, one at a time
void free_unused()
{
	for (auto &stream : streams) {
		char *ring;
		{
			const qos::SpinLock::Hold hold{lock};
			ring = take_if_unused(stream);
		}
		delete[] ring;
	}
}

class StreamLayer final : public layers::Layer {
public:
	constexpr StreamLayer() = default;

	bool status(const std::uint32_t program, const std::string_view path, Entry &entry) override
	{
		if (path.empty()) {
			entry = layers::entry_named({}, Type::DIRECTORY, NO_SIZE);
			return true;
		}
		const qos::SpinLock::Hold hold{lock};
		const auto *const stream = find_for(program, path);
		if (stream == nullptr) {
			return false;
		}
		entry = layers::entry_named(path, Type::STREAM, stream->used);
		return true;
	}

	std::uint32_t read(const std::uint32_t program, const std::string_view path, std::uint32_t,
		const std::span<char> buffer) override
	{
		const qos::SpinLock::Hold hold{lock};
		auto *const stream = find_for(program, path);
		if (stream == nullptr) {
			return NO_SIZE;
		}
		if (stream->used == 0 && !buffer.empty()) {
			return is_gone(*stream, StreamEnd::WRITER) ? 0 : NOT_YET;
		}
		const auto count = std::min({static_cast<std::uint32_t>(buffer.size()), stream->used, PIECE});
		const auto until_end = std::min(count, STREAM_SIZE - stream->first);
		memcpy(buffer.data(), stream->ring + stream->first, until_end);
		memcpy(buffer.data() + until_end, stream->ring, count - until_end);
		stream->first = (stream->first + count) % STREAM_SIZE;
		stream->used -= count;
		return count;
	}

	std::uint32_t write(const std::uint32_t program, const std::string_view path, std::uint32_t,
		const std::span<const char> data) override
	{
		const qos::SpinLock::Hold hold{lock};
		auto *const stream = find_for(program, path);
		if (stream == nullptr || is_gone(*stream, StreamEnd::READER)) {
			return NO_SIZE;
		}
		const auto size = static_cast<std::uint32_t>(data.size());
		const auto room = STREAM_SIZE - stream->used;
		if (room < std::min(size, STREAM_PIECE)) {
			return NOT_YET;
		}
		const auto count = std::min({size, room, PIECE});
		const auto at = (stream->first + stream->used) % STREAM_SIZE;
		const auto until_end = std::min(count, STREAM_SIZE - at);
		memcpy(stream->ring + at, data.data(), until_end);
		memcpy(stream->ring, data.data() + until_end, count - until_end);
		stream->used += count;
		return count;
	}

	bool create(const std::uint32_t program, const std::string_view path) override
	{
		const auto family = programs::family(program);
		if (path.empty() || path.size() > STREAM_NAME || path.find('/') != std::string_view::npos || family == programs::NONE) {
			return false;
		}
		free_unused();
		auto *const ring = new (std::nothrow) char[STREAM_SIZE];
		if (ring == nullptr) {
			return false;
		}
		{
			const qos::SpinLock::Hold hold{lock};
			const auto free = std::ranges::find(streams, nullptr, &Stream::ring);
			if (free != std::end(streams) && find(path) == nullptr) {
				*free = Stream{};
				free->ring = ring;
				free->maker = program;
				free->family = family;
				free->name_length = static_cast<std::uint32_t>(path.size());
				memcpy(free->name, path.data(), path.size());
				return true;
			}
		}
		delete[] ring;
		return false;
	}

	bool remove(const std::uint32_t program, const std::string_view path) override
	{
		char *ring;
		{
			const qos::SpinLock::Hold hold{lock};
			auto *const stream = find_for(program, path);
			if (stream == nullptr || stream->is_removed) {
				return false;
			}
			stream->is_removed = true;
			ring = take_if_unused(*stream);
		}
		delete[] ring;
		return true;
	}

	bool entry(const std::uint32_t program, const std::string_view directory, std::uint32_t index, Entry &entry) override
	{
		if (!directory.empty()) {
			return false;
		}
		const auto family = programs::family(program);
		const qos::SpinLock::Hold hold{lock};
		for (const auto &stream : streams) {
			if (stream.ring != nullptr && stream.family == family && has_name(stream) && index-- == 0) {
				entry = layers::entry_named(stream.name_view(), Type::STREAM, 0);
				return true;
			}
		}
		return false;
	}

	bool space(std::uint32_t, Space &space) override
	{
		const qos::SpinLock::Hold hold{lock};
		const auto free = static_cast<std::uint32_t>(std::ranges::count(streams, nullptr, &Stream::ring));
		space = Space{VolumeKind::MEMORY, 1, MOST_STREAMS * STREAM_SIZE, free * STREAM_SIZE};
		return true;
	}

	bool set_flags(const std::uint32_t program, const std::string_view path, const std::uint32_t flags) override
	{
		return layers::same_flags(*this, program, path, flags);	// keeps none
	}

	bool make_directory(std::uint32_t, std::string_view) override { return false; }
	bool truncate(std::uint32_t, std::string_view, std::uint32_t) override { return false; }
	bool rename(std::uint32_t, std::string_view, std::string_view) override { return false; }
	std::uint32_t target(std::uint32_t, std::string_view, std::span<char>) override { return NO_SIZE; }
	bool attach(std::uint32_t) override { return true; }
	void forget(std::uint32_t) override {}
};

constinit StreamLayer layer;

} // namespace fs::streams::detail

namespace fs::streams {

bool connect(const std::uint32_t program, const std::string_view name, const StreamEnd end)
{
	const qos::SpinLock::Hold hold{detail::lock};
	auto *const stream = detail::find_for(program, name);
	if (stream == nullptr || !detail::has_name(*stream)) {
		return false;
	}
	auto &ends = stream->of(end);
	++ends.count;
	ends.had_any = true;
	return true;
}

void disconnect(const std::string_view name, const StreamEnd end)
{
	char *ring = nullptr;
	{
		const qos::SpinLock::Hold hold{detail::lock};
		auto *const stream = detail::find(name);
		if (stream == nullptr || stream->of(end).count == 0) {
			return;
		}
		--stream->of(end).count;
		ring = detail::take_if_unused(*stream);
	}
	delete[] ring;
}

} // namespace fs::streams

namespace fs::layers {

Layer &stream_layer()
{
	return streams::detail::layer;
}

} // namespace fs::layers
