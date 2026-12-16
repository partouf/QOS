#include "engine_tests.h"
#include "copy_engine.h"
#include "video_memory.h"

#include "qos/memory.h"
#include "qos/modules/memory.h"
#include "qos/modules/uptime.h"

#include <cstdint>

namespace radeon::engine_tests::detail {

constexpr std::uint32_t WORD = sizeof(std::uint32_t);

// Two places in the module's piece of memory with room around them
constexpr std::uint32_t WORDS = 32 * 1024;
constexpr std::uint32_t FIRST = 256 * 1024;
constexpr std::uint32_t SECOND = 512 * 1024;
static_assert(FIRST >= video_memory::ENGINE_END && FIRST + (WORDS + 1) * WORD <= SECOND
	&& SECOND + (WORDS + 1) * WORD <= video_memory::SIZE);
constexpr std::uint32_t UNTOUCHED = 0x5A5A5A5A;	// before and after what is filled

std::uint32_t pattern(const std::uint32_t word) { return word * 0x9E3779B1u; }

// MB per second; timed() runs what it times again and again for a while
constexpr std::uint32_t LEAST_MILLISECONDS = 50;
template <typename Once>
std::uint32_t timed(const std::uint32_t bytes, const Once once)
{
	const auto start = uptime::milliseconds();
	std::uint32_t turns = 0;
	std::uint32_t took = 0;
	do {
		if (!once()) {
			return 0;
		}
		++turns;
		took = static_cast<std::uint32_t>(uptime::milliseconds() - start);
	} while (took < LEAST_MILLISECONDS);
	return bytes / 1024 * turns / 125 * 128 / took;	// KB in ms, and 1024 / 1000 (no 64-bit division in a module)
}

} // namespace radeon::engine_tests::detail

namespace radeon::engine_tests {

Result write_a_word(const cards::Found &card)
{
	constexpr std::uint32_t BEFORE = 0xCAFEDEAD;
	constexpr std::uint32_t AFTER = 0xDEADBEEF;
	copy_engine::Session session{card};
	if (session.result() != Result::DONE) {
		return session.result();
	}
	auto &word = *reinterpret_cast<volatile std::uint32_t *>(video_memory::piece(card) + detail::FIRST);
	word = BEFORE;
	session.write_word(video_memory::gpu_address(card) + detail::FIRST, AFTER);
	if (!session.finish()) {
		return Result::NO_ANSWER;
	}
	return word == AFTER ? Result::DONE : Result::WRONG_DATA;
}

Result fill_and_copy(const cards::Found &card)
{
	namespace d = detail;
	copy_engine::Session session{card};
	if (session.result() != Result::DONE) {
		return session.result();
	}
	const auto piece = video_memory::piece(card);
	const auto gpu = video_memory::gpu_address(card);
	auto *const first = reinterpret_cast<volatile std::uint32_t *>(piece + d::FIRST);
	auto *const second = reinterpret_cast<volatile std::uint32_t *>(piece + d::SECOND);

	// Filled: every word, and none beside them
	constexpr std::uint32_t VALUE = 0x12345678;
	first[-1] = d::UNTOUCHED;
	first[d::WORDS] = d::UNTOUCHED;
	session.fill(gpu + d::FIRST, d::WORDS, VALUE);
	if (!session.finish()) {
		return Result::NO_ANSWER;
	}
	for (std::uint32_t word = 0; word < d::WORDS; ++word) {
		if (first[word] != VALUE) {
			return Result::WRONG_DATA;
		}
	}
	if (first[-1] != d::UNTOUCHED || first[d::WORDS] != d::UNTOUCHED) {
		return Result::WRONG_DATA;
	}

	// Copied, in so many pieces that the ring goes round a few times
	constexpr std::uint32_t PIECE = 128;
	static_assert(d::WORDS % PIECE == 0);
	for (std::uint32_t word = 0; word < d::WORDS; ++word) {
		first[word] = d::pattern(word);
	}
	second[-1] = d::UNTOUCHED;
	second[d::WORDS] = d::UNTOUCHED;
	for (std::uint32_t at = 0; at < d::WORDS; at += PIECE) {
		session.copy(gpu + d::SECOND + at * d::WORD, gpu + d::FIRST + at * d::WORD, PIECE);
		if (!session.finish()) {
			return Result::NO_ANSWER;
		}
	}
	for (std::uint32_t word = 0; word < d::WORDS; ++word) {
		if (second[word] != d::pattern(word)) {
			return Result::WRONG_DATA;
		}
	}
	return second[-1] == d::UNTOUCHED && second[d::WORDS] == d::UNTOUCHED ? Result::DONE : Result::WRONG_DATA;
}

Result measure(const cards::Found &card, Speeds &speeds)
{
	namespace d = detail;
	constexpr std::uint32_t HALF = video_memory::MEASURED / 2;
	constexpr std::uint32_t VALUE = 0x87654321;
	speeds = Speeds{};
	{
		copy_engine::Session session{card};
		if (session.result() != Result::DONE) {
			return session.result();
		}
		const auto gpu = video_memory::gpu_address(card);
		const auto from = gpu - video_memory::MEASURED;
		const auto to = from + HALF;
		speeds.card_fills = d::timed(HALF, [&] {
			session.fill(from, HALF / d::WORD, VALUE);
			return session.finish();
		});
		speeds.card_copies = speeds.card_fills == 0 ? 0 : d::timed(HALF, [&] {
			session.copy(to, from, HALF / d::WORD);
			return session.finish();
		});
		if (speeds.card_copies == 0) {
			return Result::NO_ANSWER;
		}
		// whether the last of it got there: brought to where the processor can look
		session.fill(gpu + d::FIRST, d::WORDS, 0);
		session.copy(gpu + d::FIRST, to + HALF - d::WORDS * d::WORD, d::WORDS);
		if (!session.finish()) {
			return Result::NO_ANSWER;
		}
	}
	const auto piece = video_memory::piece(card);
	const auto *const brought = reinterpret_cast<const volatile std::uint32_t *>(piece + d::FIRST);
	for (std::uint32_t word = 0; word < d::WORDS; ++word) {
		if (brought[word] != VALUE) {
			return Result::WRONG_DATA;
		}
	}

	// The processor, in the same memory, then in normal memory
	constexpr std::uint32_t BYTES = d::WORDS * d::WORD;
	const auto fills = [](void *const at) { return [at] { memset(at, 0x21, BYTES); return true; }; };
	const auto copies = [](void *const to, const void *const from) { return [to, from] { memcpy(to, from, BYTES); return true; }; };
	auto *const first = reinterpret_cast<void *>(piece + d::FIRST);
	auto *const second = reinterpret_cast<void *>(piece + d::SECOND);
	speeds.processor_fills = d::timed(BYTES, fills(first));
	speeds.processor_copies = d::timed(BYTES, copies(second, first));
	const auto normal = memory::allocate(2 * BYTES);
	if (normal != 0) {
		auto *const start = reinterpret_cast<char *>(normal);
		speeds.normal_fills = d::timed(BYTES, fills(start));
		speeds.normal_copies = d::timed(BYTES, copies(start + BYTES, start));
		memory::free(normal);
	}
	return Result::DONE;
}

} // namespace radeon::engine_tests
