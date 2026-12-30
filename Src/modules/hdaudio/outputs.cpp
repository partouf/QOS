#include "outputs.h"
#include "codec.h"
#include "controller.h"

#include "qos/abi/hardware.h"
#include "qos/memory.h"
#include "qos/spinlock.h"
#include "qos/text_line.h"
#include "qos/modules/debug.h"
#include "qos/modules/memory.h"
#include "qos/modules/pci.h"
#include "qos/modules/programs.h"
#include "qos/modules/uptime.h"

#include <algorithm>
#include <cstdint>
#include <new>
#include <span>

namespace hdaudio::outputs::detail {

constexpr std::uint8_t MULTIMEDIA = 0x04;
constexpr std::uint8_t HD_AUDIO = 0x03;
QOS_HARDWARE(DRIVEN) = {qos::hardware::pci_class("HD Audio", MULTIMEDIA, HD_AUDIO)};

constexpr std::uint32_t MOST = 4;
constexpr std::uint32_t BUFFER = 64 * 1024;	// 0.34 s
constexpr std::uint32_t PAIR = 4;		// bytes: left and right
// The controller fetches ahead: samples closer than this to where it says
// it is may have gone already
constexpr std::uint32_t AHEAD = 4 * 1024;

// No member initialisers: zero, in .bss
struct Place {
	Controller controller;
	Output output;
	Shared buffer;
	char *originals;		// what waits, at the same places, before the volume
	bool is_playing;
	std::uint32_t program;		// whose samples wait or come; programs::NONE
	std::uint32_t position;		// in the buffer, at the last look
	std::uint32_t written;		// bytes from there that are to be played
};

Place places[MOST];
constinit qos::SpinLock locks[MOST];	// a place's

qos::SpinLock &lock_of(const Place &place) { return locks[&place - places]; }
std::uint32_t count;
std::uint32_t chosen;	// CHOSEN's index (atomically)

std::uint32_t index_of(const std::uint32_t index)
{
	return index == CHOSEN ? __atomic_load_n(&chosen, __ATOMIC_RELAXED) : index;
}

constinit std::uint32_t volume = FULL_VOLUME;	// both only atomically
constinit bool is_muted = false;

// What a sample is multiplied by, FULL_SCALE: as it is
constexpr std::int32_t FULL_SCALE = 1 << 15;
std::int32_t scale()
{
	if (__atomic_load_n(&is_muted, __ATOMIC_ACQUIRE)) {
		return 0;
	}
	const auto now = __atomic_load_n(&volume, __ATOMIC_ACQUIRE);
	return static_cast<std::int32_t>(now * now * FULL_SCALE / (FULL_VOLUME * FULL_VOLUME));
}

// bytes of the originals from at on to the controller's buffer, at the
// volume as it is now; not past the buffer's end
void make_playable(Place &place, const std::uint32_t at, const std::uint32_t bytes)
{
	const auto scale = detail::scale();
	const auto *const from = reinterpret_cast<const std::int16_t *>(place.originals + at);
	auto *const to = reinterpret_cast<std::int16_t *>(place.buffer.address + at);
	if (scale == FULL_SCALE) {
		memcpy(to, from, bytes);
	} else {
		for (std::uint32_t i = 0; i < bytes / sizeof(std::int16_t); ++i) {
			to[i] = static_cast<std::int16_t>(from[i] * scale / FULL_SCALE);
		}
	}
	sync(place.buffer.address + at, bytes);
}

// How far the controller got since the last look: that made silent. Lock held
void look(Place &place)
{
	const auto now = place.controller.position() % BUFFER / PAIR * PAIR;
	const auto played = (now + BUFFER - place.position) % BUFFER;
	const auto first = std::min(played, BUFFER - place.position);
	memset(reinterpret_cast<void *>(place.buffer.address + place.position), 0, first);
	sync(place.buffer.address + place.position, first);
	memset(reinterpret_cast<void *>(place.buffer.address), 0, played - first);
	sync(place.buffer.address, played - first);
	place.position = now;
	place.written -= std::min(place.written, played);
}

// The boot processor's loop, at least every 10 ms: often enough not to miss
// a round
void look_after_all(std::uintptr_t)
{
	for (std::uint32_t i = 0; i < count; ++i) {
		auto &place = places[i];
		const qos::SpinLock::Hold hold{lock_of(place)};
		if (!place.is_playing) {
			continue;
		}
		look(place);
		if (place.written == 0 && programs::family(place.program) == programs::NONE) {
			place.controller.stop();
			place.is_playing = false;
			place.program = programs::NONE;
		}
	}
}

bool start(Place &place)
{
	memset(reinterpret_cast<void *>(place.buffer.address), 0, BUFFER);
	sync(place.buffer.address, BUFFER);
	place.position = 0;
	place.written = 0;
	place.is_playing = place.controller.play(place.buffer, codec::FORMAT);
	return place.is_playing;
}

// The first codec that plays, behind one controller; false if none does
bool set_up(Place &place, const std::uint32_t index, const pci::Device &device)
{
	pci::Bar bar;
	if (!pci::bar(index, 0, bar) || (bar.flags & pci::BAR_IO) != 0 || bar.address == 0) {
		return false;
	}
	const auto command = pci::read(device.bus, device.slot, device.function, pci::COMMAND);
	pci::write(device.bus, device.slot, device.function, pci::COMMAND,
		(command & 0xFFFF) | pci::COMMAND_MEMORY | pci::COMMAND_BUS_MASTER | pci::COMMAND_NO_INTERRUPTS);
	const auto mapped = memory::map_device(static_cast<std::uint32_t>(bar.address), static_cast<std::uint32_t>(bar.address >> 32),
		static_cast<std::uint32_t>(bar.size));
	const auto buffer = allocate_shared(BUFFER);
	place.originals = new (std::nothrow) char[BUFFER]{};
	if (mapped == 0 || !buffer || place.originals == nullptr || !place.controller.start(mapped)) {
		return false;
	}
	place.buffer = *buffer;
	constexpr std::uint32_t MOST_CODECS = 15;
	for (std::uint32_t address = 0; address < MOST_CODECS; ++address) {
		if ((place.controller.codecs() >> address & 1) == 0) {
			continue;
		}
		if (const auto found = codec::set_up(place.controller, address); found.ways != 0) {
			place.output = Output{device.vendor, device.device, found.id, found.kind, static_cast<std::uint8_t>(found.ways), {}};
			return true;
		}
	}
	return false;
}

} // namespace hdaudio::outputs::detail

namespace hdaudio::outputs {

bool init()
{
	pci::Device device;
	for (std::uint32_t index = 0; pci::device(index, device) && detail::count < detail::MOST; ++index) {
		if (!qos::hardware::is_driven(detail::DRIVEN, device)) {
			continue;
		}
		auto &place = detail::places[detail::count];
		const bool can_play = detail::set_up(place, index, device);
		qos::TextLine line;
		line.add("hdaudio: ").add_hex(device.vendor).add(":").add_hex(device.device);
		if (!can_play) {
			debug::print(line.add(": nothing to play on (codecs ").add_hex(place.controller.codecs()).add(")\n").view());
			continue;
		}
		debug::print(line.add(place.output.kind == Kind::HDMI ? ", HDMI, " : ", jacks, ").add_number(place.output.ways)
			.add(", codec ").add_hex(place.output.codec).add("\n").view());
		++detail::count;
	}
	for (std::uint32_t i = detail::count; i-- > 0;) {	// the first with jacks, at the end
		if (detail::places[i].output.kind == Kind::JACKS) {
			detail::chosen = i;
		}
	}
	return detail::count == 0 || uptime::in_background(&detail::look_after_all, 0);
}

bool describe(const std::uint32_t index, Output &output)
{
	if (index >= detail::count) {
		return false;
	}
	output = detail::places[index].output;
	return true;
}

bool choose(const std::uint32_t index)
{
	if (index >= detail::count) {
		return false;
	}
	__atomic_store_n(&detail::chosen, index, __ATOMIC_RELAXED);
	return true;
}

std::uint32_t write(const std::uint32_t wanted, const std::span<const char> samples)
{
	namespace d = detail;
	const auto index = d::index_of(wanted);
	if (index >= d::count) {
		return FAILED;
	}
	auto &place = d::places[index];
	const auto program = programs::current();
	const qos::SpinLock::Hold hold{d::lock_of(place)};
	if (place.program != program && place.program != programs::NONE && programs::family(place.program) != programs::NONE) {
		return FAILED;
	}
	place.program = program;
	if (!place.is_playing && !d::start(place)) {
		return FAILED;
	}
	d::look(place);
	if (place.written < d::AHEAD) {	// silence up to there, also in the originals
		const auto from = (place.position + place.written) % d::BUFFER;
		const auto gap = d::AHEAD - place.written;
		const auto before_end = std::min(gap, d::BUFFER - from);
		memset(place.originals + from, 0, before_end);
		memset(place.originals, 0, gap - before_end);
	}
	place.written = std::max(place.written, d::AHEAD);	// else what it fetched already is missed
	const auto room = d::BUFFER - d::AHEAD - place.written;
	const auto bytes = std::min<std::uint32_t>(samples.size(), room) / d::PAIR * d::PAIR;
	const auto at = (place.position + place.written) % d::BUFFER;
	const auto first = std::min(bytes, d::BUFFER - at);
	memcpy(place.originals + at, samples.data(), first);
	memcpy(place.originals, samples.data() + first, bytes - first);
	d::make_playable(place, at, first);
	d::make_playable(place, 0, bytes - first);
	place.written += bytes;
	return bytes;
}

void set_loudness(const std::uint32_t volume, const bool is_muted)
{
	namespace d = detail;
	__atomic_store_n(&d::volume, std::min(volume, FULL_VOLUME), __ATOMIC_RELEASE);
	__atomic_store_n(&d::is_muted, is_muted, __ATOMIC_RELEASE);
	for (std::uint32_t i = 0; i < d::count; ++i) {
		auto &place = d::places[i];
		const qos::SpinLock::Hold hold{d::lock_of(place)};
		if (!place.is_playing) {
			continue;
		}
		d::look(place);
		if (place.written <= d::AHEAD) {
			continue;	// all fetched already
		}
		const auto at = (place.position + d::AHEAD) % d::BUFFER;
		const auto bytes = (place.written - d::AHEAD) / d::PAIR * d::PAIR;
		const auto first = std::min(bytes, d::BUFFER - at);
		d::make_playable(place, at, first);
		d::make_playable(place, 0, bytes - first);
	}
}

std::uint32_t volume()
{
	return __atomic_load_n(&detail::volume, __ATOMIC_ACQUIRE);
}

bool is_muted()
{
	return __atomic_load_n(&detail::is_muted, __ATOMIC_ACQUIRE);
}

std::uint32_t waiting(const std::uint32_t wanted)
{
	const auto index = detail::index_of(wanted);
	if (index >= detail::count) {
		return 0;
	}
	auto &place = detail::places[index];
	const qos::SpinLock::Hold hold{detail::lock_of(place)};
	if (!place.is_playing) {
		return 0;
	}
	detail::look(place);
	return place.written;
}

} // namespace hdaudio::outputs
