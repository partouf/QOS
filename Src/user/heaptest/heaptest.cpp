// heaptest PAGES [MARK]: grow the heap one page at a time (GROW_HEAP) up to
// PAGES pages, write MARK and the page's index into every page, then check
// all of them; exits with 0 if every page still holds its own, else with the
// number of pages that don't. Several at once on several processors test
// the frame allocator: two programs given the same frame overwrite each
// other's pages. To grow at the same time, each first waits until the
// TSC's upper half changes (every 2^32 cycles, about a second): programs
// started within that time begin together. Exits with 0xFFFFFFFF for bad arguments, 0xFFFFFFFE if the
// heap can't grow that far.
#include "qos/runtime/print.h"
#include "qos/runtime/heap.h"
#include "qos/runtime/program.h"

#include <charconv>
#include <cstdint>
#include <string_view>

namespace heaptest::detail {

constexpr int BAD_ARGUMENTS = -1;
constexpr int NO_MEMORY = -2;
constexpr std::uint32_t WORDS = 4096 / sizeof(std::uint32_t);

bool parse(const std::string_view text, std::uint32_t &value)
{
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
	return error == std::errc{} && end == text.data() + text.size() && !text.empty();
}

std::uint32_t tsc_high()
{
	std::uint32_t low;
	std::uint32_t high;
	asm volatile("rdtsc" : "=a"(low), "=d"(high));
	return high;
}

void wait_for_tsc_boundary()
{
	const auto start = tsc_high();
	while (tsc_high() == start) {
		asm volatile("pause");
	}
}

std::uint32_t pattern(const std::uint32_t mark, const std::uint32_t page, const std::uint32_t word)
{
	return (mark << 24) ^ (page << 10) ^ word;
}

} // namespace heaptest::detail

int main()
{
	const auto arguments = qos::runtime::arguments();
	std::uint32_t pages = 0;
	std::uint32_t mark = 0;
	if (arguments.empty() || arguments.size() > 2 || !heaptest::detail::parse(arguments[0], pages)
		|| (arguments.size() == 2 && !heaptest::detail::parse(arguments[1], mark))) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: heaptest PAGES [MARK]");
		return heaptest::detail::BAD_ARGUMENTS;
	}
	heaptest::detail::wait_for_tsc_boundary();
	auto *const first = static_cast<std::uint32_t *>(qos::runtime::grow_heap(0));
	for (std::uint32_t page = 0; page < pages; ++page) {
		auto *const words = static_cast<std::uint32_t *>(qos::runtime::grow_heap(1));
		if (words != first + page * heaptest::detail::WORDS) {	// nothing else may grow it meanwhile
			qos::runtime::println(qos::runtime::stream::err(), "heaptest {}: page {} not where expected", mark, page);
			return heaptest::detail::NO_MEMORY;
		}
		if (words == nullptr) {
			qos::runtime::println(qos::runtime::stream::err(), "heaptest {}: no page {} of {}", mark, page, pages);
			return heaptest::detail::NO_MEMORY;
		}
		for (std::uint32_t word = 0; word < heaptest::detail::WORDS; ++word) {
			words[word] = heaptest::detail::pattern(mark, page, word);
		}
	}
	std::uint32_t wrong = 0;
	for (std::uint32_t page = 0; page < pages; ++page) {
		const auto *const words = first + page * heaptest::detail::WORDS;
		for (std::uint32_t word = 0; word < heaptest::detail::WORDS; ++word) {
			if (words[word] != heaptest::detail::pattern(mark, page, word)) {
				++wrong;
				break;
			}
		}
	}
	qos::runtime::println("heaptest {}: {} pages, {} wrong", mark, pages, wrong);
	return static_cast<int>(wrong);
}
