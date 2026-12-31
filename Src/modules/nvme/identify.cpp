// Identify's bytes (identify.h)
#include "identify.h"

namespace nvme::identify::detail {

std::uint64_t number_at(const Page page, const std::uint32_t offset, const std::uint32_t bytes)
{
	std::uint64_t value = 0;
	for (std::uint32_t i = 0; i < bytes; ++i) {
		value |= std::uint64_t{page[offset + i]} << (8 * i);
	}
	return value;
}

} // namespace nvme::identify::detail

namespace nvme::identify {

ControllerFacts controller_facts(const Page page)
{
	constexpr std::uint32_t MODEL = 24;
	constexpr std::uint32_t MODEL_BYTES = 40;
	constexpr std::uint32_t MOST_DATA = 77;	// a power of two pages; 0 no limit
	constexpr std::uint32_t NAMESPACES = 516;
	std::string_view model{reinterpret_cast<const char *>(&page[MODEL]), MODEL_BYTES};
	while (!model.empty() && (model.back() == ' ' || model.back() == '\0')) {
		model.remove_suffix(1);
	}
	const auto power = page[MOST_DATA];
	return {.model = model, .namespaces = static_cast<std::uint32_t>(detail::number_at(page, NAMESPACES, 4)),
		.most_pages = power == 0 || power > 31 ? 0 : 1u << power};
}

std::optional<NamespaceFacts> namespace_facts(const Page page)
{
	constexpr std::uint32_t SIZE = 0;
	constexpr std::uint32_t FORMAT = 26;	// bits 0-3 which one is used, bits 5-6 its upper bits
	constexpr std::uint32_t PROTECTION = 29;
	constexpr std::uint32_t FORMATS = 128;	// 4 bytes each: metadata bytes (16 bits), block size as a power of two
	const std::uint32_t format = (page[FORMAT] & 0xFu) | (page[FORMAT] >> 5 & 3u) << 4;
	const auto at = FORMATS + format * 4;
	const auto metadata = detail::number_at(page, at, 2);
	const std::uint32_t bits = page[at + 2];
	const auto blocks = detail::number_at(page, SIZE, 8);
	if (blocks == 0 || metadata != 0 || (page[PROTECTION] & 7) != 0 || bits < 9 || bits > 16) {
		return std::nullopt;
	}
	return NamespaceFacts{.blocks = blocks, .block_bits = bits};
}

} // namespace nvme::identify
