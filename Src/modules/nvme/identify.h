#pragma once
// What Identify's 4096 bytes say (NVM Express Base Specification, 5.17).
// Pure: tested on the build machine (tools/tests/nvme_test.cpp).
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace nvme::identify {

constexpr std::uint32_t BYTES = 4096;
using Page = std::span<const std::uint8_t, BYTES>;

struct ControllerFacts {
	std::string_view model;	// in the page
	std::uint32_t namespaces;	// the highest number one can have
	std::uint32_t most_pages;	// of 4KB in a command; 0: no limit
};
ControllerFacts controller_facts(Page page);

struct NamespaceFacts {
	std::uint64_t blocks;
	std::uint32_t block_bits;	// a block is 2^block_bits bytes
};
// Nothing if it is empty or can't be read by this module (blocks smaller than
// 512 bytes or bigger than 64KB, with metadata or protection information)
std::optional<NamespaceFacts> namespace_facts(Page page);

} // namespace nvme::identify
