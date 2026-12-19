#include "controller.h"

#include "qos/modules/memory.h"
#include "qos/modules/uptime.h"

#include <cstdint>
#include <optional>

namespace hdaudio::detail {

// Registers (offsets in BAR 0)
constexpr std::uint32_t CAPABILITIES = 0x00;	// 16 bits: streams in bits 12-15 (out), 8-11 (in)
constexpr std::uint32_t CONTROL = 0x08;
constexpr std::uint32_t NOT_IN_RESET = 1u << 0;
constexpr std::uint32_t CODECS_THERE = 0x0E;	// 16 bits
constexpr std::uint32_t INTERRUPTS = 0x20;
constexpr std::uint32_t COMMANDS = 0x40;	// the ring of commands (CORB)
constexpr std::uint32_t ANSWERS = 0x50;		// of answers (RIRB): the same layout
constexpr std::uint32_t RING_ADDRESS = 0x0;
constexpr std::uint32_t RING_ADDRESS_HIGH = 0x4;
constexpr std::uint32_t RING_WRITE = 0x8;	// 16 bits
constexpr std::uint32_t RING_READ = 0xA;	// of the commands'; of the answers': after how many it says so
constexpr std::uint16_t RING_RESET = 1u << 15;
constexpr std::uint32_t RING_CONTROL = 0xC;	// 8 bits
constexpr std::uint8_t RING_RUN = 1u << 1;
constexpr std::uint8_t RING_SAYS_SO = 1u << 0;	// its status is set then; interrupts are off as a whole (INTERRUPTS)
constexpr std::uint32_t RING_STATUS = 0xD;
constexpr std::uint8_t RING_STATUS_BITS = 0x5;	// written: cleared
constexpr std::uint32_t RING_SIZE = 0xE;	// what it can: bits 4-6; chosen: 0-1

constexpr std::uint32_t FIRST_STREAM = 0x80;
constexpr std::uint32_t STREAM_BYTES = 0x20;
constexpr std::uint32_t STREAM_CONTROL = 0x00;	// 24 bits
constexpr std::uint8_t STREAM_RESET = 1u << 0;
constexpr std::uint8_t STREAM_RUN = 1u << 1;
constexpr std::uint32_t STREAM_NUMBER = 0x02;	// 8 bits: in 4-7
constexpr std::uint32_t STREAM_POSITION = 0x04;
constexpr std::uint32_t STREAM_LENGTH = 0x08;
constexpr std::uint32_t STREAM_LAST_PIECE = 0x0C;	// 16 bits
constexpr std::uint32_t STREAM_FORMAT = 0x12;		// 16 bits
constexpr std::uint32_t STREAM_PIECES = 0x18;
constexpr std::uint32_t STREAM_PIECES_HIGH = 0x1C;

constexpr std::uint32_t PAGE = 4096;
constexpr std::uint32_t ANSWERS_AT = PAGE / 2;	// 256 commands take 1KB, 256 answers 2KB

struct Piece {
	std::uint32_t address, address_high, bytes, says_so;
};

// The largest ring it can have: its entries, and how the register says it
struct RingSize {
	std::uint32_t entries;
	std::uint8_t chosen;
};
RingSize largest(const std::uint8_t can)
{
	return (can & 0x40) != 0 ? RingSize{256, 2} : (can & 0x20) != 0 ? RingSize{16, 1} : RingSize{2, 0};
}

} // namespace hdaudio::detail

namespace hdaudio {

std::optional<Shared> allocate_shared(const std::uint32_t size)
{
	const auto address = memory::allocate_dma(size);
	if (address == 0) {
		return std::nullopt;
	}
	return Shared{address, memory::physical(address), size};
}

void sync(const std::uintptr_t address, const std::uint32_t size)
{
	constexpr std::uintptr_t LINE = 64;
	for (auto line = address & ~(LINE - 1); line < address + size; line += LINE) {
		asm volatile("clflush byte ptr [%0]" : : "r"(line) : "memory");
	}
#if defined(__x86_64__)
	asm volatile("lock add dword ptr [rsp], 0" : : : "memory", "cc");
#else
	asm volatile("lock add dword ptr [esp], 0" : : : "memory", "cc");
#endif
}

std::uint8_t Controller::read8(const std::uint32_t offset) const
{
	return *reinterpret_cast<const volatile std::uint8_t *>(registers_ + offset);
}

std::uint16_t Controller::read16(const std::uint32_t offset) const
{
	return *reinterpret_cast<const volatile std::uint16_t *>(registers_ + offset);
}

std::uint32_t Controller::read32(const std::uint32_t offset) const
{
	return *reinterpret_cast<const volatile std::uint32_t *>(registers_ + offset);
}

void Controller::write8(const std::uint32_t offset, const std::uint8_t value) const
{
	*reinterpret_cast<volatile std::uint8_t *>(registers_ + offset) = value;
}

void Controller::write16(const std::uint32_t offset, const std::uint16_t value) const
{
	*reinterpret_cast<volatile std::uint16_t *>(registers_ + offset) = value;
}

void Controller::write32(const std::uint32_t offset, const std::uint32_t value) const
{
	*reinterpret_cast<volatile std::uint32_t *>(registers_ + offset) = value;
}

template <typename IsDone>
bool Controller::wait_until(const IsDone is_done) const
{
	constexpr std::uint32_t MOST_MILLISECONDS = 50;
	const auto start = uptime::milliseconds();
	while (!is_done()) {
		if (uptime::milliseconds() - start > MOST_MILLISECONDS) {
			return false;
		}
		asm volatile("pause");
	}
	return true;
}

bool Controller::start(const std::uintptr_t mapped)
{
	registers_ = mapped;
	write32(detail::CONTROL, read32(detail::CONTROL) & ~detail::NOT_IN_RESET);
	if (!wait_until([this] { return (read32(detail::CONTROL) & detail::NOT_IN_RESET) == 0; })) {
		return false;
	}
	const auto rest = [](const std::uint32_t milliseconds) {
		const auto from = uptime::milliseconds();
		while (uptime::milliseconds() - from <= milliseconds) {
			asm volatile("pause");
		}
	};
	rest(1);	// at least 0.1 ms in reset
	write32(detail::CONTROL, read32(detail::CONTROL) | detail::NOT_IN_RESET);
	if (!wait_until([this] { return (read32(detail::CONTROL) & detail::NOT_IN_RESET) != 0; })) {
		return false;
	}
	rest(2);	// codecs have 0.521 ms to say that they are there
	codecs_ = read16(detail::CODECS_THERE) & 0x7FFF;
	write32(detail::INTERRUPTS, 0);
	return start_commands();
}

bool Controller::start_commands()
{
	namespace d = detail;
	const auto memory = allocate_shared(d::PAGE);
	if (!memory) {
		return false;
	}
	commands_ = *memory;
	for (const auto ring : {d::COMMANDS, d::ANSWERS}) {
		write8(ring + d::RING_CONTROL, 0);
		const bool is_answers = ring == d::ANSWERS;
		const auto size = d::largest(read8(ring + d::RING_SIZE));
		(is_answers ? answer_entries_ : command_entries_) = size.entries;
		write8(ring + d::RING_SIZE, size.chosen);
		write32(ring + d::RING_ADDRESS, commands_.physical + (is_answers ? d::ANSWERS_AT : 0));
		write32(ring + d::RING_ADDRESS_HIGH, 0);
	}
	write16(d::COMMANDS + d::RING_WRITE, 0);
	write16(d::COMMANDS + d::RING_READ, d::RING_RESET);
	// the bit stays until it is taken back, but not on all of them
	static_cast<void>(wait_until([this] { return (read16(d::COMMANDS + d::RING_READ) & d::RING_RESET) != 0; }));
	write16(d::COMMANDS + d::RING_READ, 0);
	write16(d::ANSWERS + d::RING_WRITE, d::RING_RESET);
	write16(d::ANSWERS + d::RING_READ, 1);	// after each
	answers_read_ = 0;
	write8(d::ANSWERS + d::RING_CONTROL, d::RING_RUN | d::RING_SAYS_SO);
	write8(d::COMMANDS + d::RING_CONTROL, d::RING_RUN);
	return true;
}

std::optional<std::uint32_t> Controller::ask(const std::uint32_t command)
{
	namespace d = detail;
	const auto next = (read16(d::COMMANDS + d::RING_WRITE) + 1u) % command_entries_;
	auto &place = reinterpret_cast<volatile std::uint32_t *>(commands_.address)[next];
	place = command;
	sync(reinterpret_cast<std::uintptr_t>(&place), sizeof(place));
	write16(d::COMMANDS + d::RING_WRITE, static_cast<std::uint16_t>(next));
	if (!wait_until([this] { return read16(d::ANSWERS + d::RING_WRITE) % answer_entries_ != answers_read_; })) {
		return std::nullopt;
	}
	answers_read_ = (answers_read_ + 1) % answer_entries_;
	const auto answer = commands_.address + d::ANSWERS_AT + answers_read_ * 8;	// the answer, then whose it is
	sync(answer, 8);
	write8(d::ANSWERS + d::RING_STATUS, d::RING_STATUS_BITS);
	return *reinterpret_cast<const volatile std::uint32_t *>(answer);
}

bool Controller::play(const Shared &buffer, const std::uint16_t format)
{
	namespace d = detail;
	constexpr std::uint32_t PIECES = 4;	// at least two
	const auto capabilities = read16(d::CAPABILITIES);
	if ((capabilities >> 12 & 0xF) == 0) {
		return false;
	}
	if (pieces_.address == 0) {
		const auto memory = allocate_shared(d::PAGE);
		if (!memory) {
			return false;
		}
		pieces_ = *memory;
	}
	stream_ = d::FIRST_STREAM + (capabilities >> 8 & 0xF) * d::STREAM_BYTES;	// after those for recording
	stop();
	write8(stream_ + d::STREAM_CONTROL, d::STREAM_RESET);
	static_cast<void>(wait_until([this] { return (read8(stream_ + d::STREAM_CONTROL) & d::STREAM_RESET) != 0; }));
	write8(stream_ + d::STREAM_CONTROL, 0);
	if (!wait_until([this] { return (read8(stream_ + d::STREAM_CONTROL) & d::STREAM_RESET) == 0; })) {
		return false;
	}
	auto *const pieces = reinterpret_cast<d::Piece *>(pieces_.address);
	const auto bytes = buffer.size / PIECES;
	for (std::uint32_t i = 0; i < PIECES; ++i) {
		pieces[i] = {buffer.physical + i * bytes, 0, bytes, 0};
	}
	sync(pieces_.address, PIECES * sizeof(d::Piece));
	write8(stream_ + d::STREAM_NUMBER, STREAM << 4);
	write32(stream_ + d::STREAM_LENGTH, buffer.size);
	write16(stream_ + d::STREAM_LAST_PIECE, PIECES - 1);
	write16(stream_ + d::STREAM_FORMAT, format);
	write32(stream_ + d::STREAM_PIECES, pieces_.physical);
	write32(stream_ + d::STREAM_PIECES_HIGH, 0);
	write8(stream_ + d::STREAM_CONTROL, d::STREAM_RUN);
	return true;
}

void Controller::stop()
{
	if (stream_ == 0) {
		return;
	}
	write8(stream_ + detail::STREAM_CONTROL, 0);
	static_cast<void>(wait_until([this] { return (read8(stream_ + detail::STREAM_CONTROL) & detail::STREAM_RUN) == 0; }));
}

std::uint32_t Controller::position() const
{
	return read32(stream_ + detail::STREAM_POSITION);
}

} // namespace hdaudio
