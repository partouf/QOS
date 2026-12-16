#include "copy_engine.h"
#include "copy_packets.h"
#include "ring.h"
#include "video_memory.h"

#include "qos/spinlock.h"
#include "qos/modules/uptime.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace radeon::copy_engine::detail {

// In the module's piece of memory, behind what video_memory::test uses
constexpr std::uint32_t RING = video_memory::TESTED;
constexpr std::uint32_t RING_WORDS = 8 * 1024;
constexpr std::uint32_t FENCE = RING + RING_WORDS * sizeof(std::uint32_t);	// the number of the last thing done
constexpr std::uint32_t NOWHERE = FENCE + 4096;	// a page for addresses that are none of the card's
static_assert(NOWHERE + 4096 == video_memory::ENGINE_END);

static_assert(MOST_COMMANDS * 5 + 32 < RING_WORDS);	// a command is at most 5 words, then the fence and filling up

constexpr std::uint32_t FETCHED_WORDS = 16;	// the engine takes so many at a time
constexpr std::uint32_t MOST_MILLISECONDS = 100;	// for anything it is asked here

constinit qos::SpinLock lock;	// the engine and its ring: one user at a time
Ring ring;			// under it, with what follows
const cards::Found *running;	// the card whose engine is on, nullptr if none
std::uint32_t finished;		// the last fence's number, since it was started

// The card's memory is reachable for its engines under its own addresses.
// The BIOS left this out; Linux does it first thing.
void open_memory(const cards::Found &card)
{
	constexpr std::uint32_t PAGE_SHIFT = 12;
	const auto first = card.card.memory_address;
	const auto last = first + card.card.memory_bytes - 1;
	card.registers.write(registers::APERTURE_DEFAULT,
		static_cast<std::uint32_t>((video_memory::gpu_address(card) + NOWHERE) >> PAGE_SHIFT));
	card.registers.write(registers::APERTURE_FIRST, static_cast<std::uint32_t>(first >> PAGE_SHIFT));
	card.registers.write(registers::APERTURE_LAST, static_cast<std::uint32_t>(last >> PAGE_SHIFT));
}

void start(const cards::Found &card, const std::uintptr_t piece)
{
	constexpr std::uint32_t BASE_SHIFT = 8;
	const auto &registers = card.registers;
	ring.init(piece + RING, RING_WORDS, copy_packets::NOTHING);
	video_memory::flush(card);
	registers.write(registers::copy::SEMAPHORE_INCOMPLETE_TIMER, 0);
	registers.write(registers::copy::SEMAPHORE_FAIL_TIMER, 0);
	const auto control = static_cast<std::uint32_t>(std::countr_zero(RING_WORDS)) << registers::copy::RING_SIZE_SHIFT;
	registers.write(registers::copy::RING_CONTROL, control);
	registers.write(registers::copy::READ_POINTER, 0);
	registers.write(registers::copy::WRITE_POINTER, 0);
	registers.write(registers::copy::RING_BASE, static_cast<std::uint32_t>((video_memory::gpu_address(card) + RING) >> BASE_SHIFT));
	registers.write(registers::copy::CONTROL,
		registers.read(registers::copy::CONTROL) & ~registers::copy::CONTEXT_EMPTY_INTERRUPT);
	registers.write(registers::copy::MODE, 1);
	registers.write(registers::copy::RING_CONTROL, control | registers::copy::RING_ENABLE);
}

void stop(const cards::Found &card)
{
	card.registers.write(registers::copy::RING_CONTROL,
		card.registers.read(registers::copy::RING_CONTROL) & ~registers::copy::RING_ENABLE);
}

// What was added to the ring is the engine's from now on
void submit(const cards::Found &card)
{
	ring.pad(FETCHED_WORDS);
	video_memory::flush(card);
	card.registers.write(registers::copy::WRITE_POINTER, ring.write_position() * sizeof(std::uint32_t));
}

// Whether is_done() within MOST_MILLISECONDS
template <typename IsDone>
bool wait_until(const IsDone is_done)
{
	const auto start = uptime::milliseconds();
	while (!is_done()) {
		if (uptime::milliseconds() - start >= MOST_MILLISECONDS) {
			return false;
		}
		asm volatile("pause");
	}
	return true;
}

} // namespace radeon::copy_engine::detail

namespace radeon::copy_engine {

Session::Session(const cards::Found &card) : hold_{detail::lock}, card_{card}, result_{Result::DONE}
{
	const auto piece = video_memory::piece(card);
	if (piece == 0) {
		result_ = Result::NOT_MAPPED;
		return;
	}
	if (detail::running == &card) {
		return;
	}
	if (detail::running != nullptr || (card.registers.read(registers::copy::RING_CONTROL) & registers::copy::RING_ENABLE) != 0
		|| (card.registers.read(registers::copy::STATUS) & registers::copy::IDLE) == 0) {
		result_ = Result::BUSY;	// someone else's, or left hanging
		return;
	}
	*reinterpret_cast<volatile std::uint32_t *>(piece + detail::FENCE) = 0;
	detail::open_memory(card);
	detail::start(card, piece);
	detail::finished = 0;
	detail::running = &card;
}

void Session::write_word(const std::uint64_t address, const std::uint32_t value)
{
	detail::ring.add(copy_packets::write_word(address, value));
}

void Session::fill(std::uint64_t address, std::uint32_t words, const std::uint32_t value)
{
	while (words != 0) {
		const auto now = std::min(words, copy_packets::MOST_WORDS);
		detail::ring.add(copy_packets::fill(address, now, value));
		address += now * sizeof(std::uint32_t);
		words -= now;
	}
}

void Session::copy(std::uint64_t to, std::uint64_t from, std::uint32_t words)
{
	while (words != 0) {
		const auto now = std::min(words, copy_packets::MOST_WORDS);
		detail::ring.add(copy_packets::copy(to, from, now));
		to += now * sizeof(std::uint32_t);
		from += now * sizeof(std::uint32_t);
		words -= now;
	}
}

bool Session::finish()
{
	detail::ring.add(copy_packets::fence(video_memory::gpu_address(card_) + detail::FENCE, ++detail::finished));
	detail::submit(card_);
	const auto &fence = *reinterpret_cast<const volatile std::uint32_t *>(video_memory::piece(card_) + detail::FENCE);
	const bool is_done = detail::wait_until([&] {
		video_memory::flush(card_);	// else the processor may see what was there
		return fence == detail::finished;
	});
	if (!is_done) {
		detail::stop(card_);
		detail::running = nullptr;
		result_ = Result::NO_ANSWER;
	}
	return is_done;
}

Engine state(const cards::Found &card)
{
	const auto &registers = card.registers;
	return Engine{
		.ring_control = registers.read(registers::copy::RING_CONTROL),
		.ring_base = registers.read(registers::copy::RING_BASE),
		.read_pointer = registers.read(registers::copy::READ_POINTER),
		.write_pointer = registers.read(registers::copy::WRITE_POINTER),
		.status = registers.read(registers::copy::STATUS),
		.graphics_status = registers.read(registers::GRAPHICS_STATUS),
		.system_status = registers.read(registers::SYSTEM_STATUS),
		.aperture_first = registers.read(registers::APERTURE_FIRST),
		.aperture_last = registers.read(registers::APERTURE_LAST),
	};
}

} // namespace radeon::copy_engine
