// The host test of the module nvme's pure parts: Identify's bytes, requests
// cut into commands, buffers as PRP entries.
#include "identify.h"
#include "registers.h"
#include "transfer.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {

int checks, failed;

void check(const bool is_right, const char *const what)
{
	++checks;
	if (!is_right) {
		++failed;
		std::printf("FAILED: %s\n", what);
	}
}

void check_identify()
{
	std::uint8_t page[nvme::identify::BYTES] = {};
	std::memset(page + 24, ' ', 40);
	std::memcpy(page + 24, "Samsung SSD 960 EVO 250GB", 25);
	page[77] = 9;
	page[516] = 1;
	const auto controller = nvme::identify::controller_facts(nvme::identify::Page{page});
	check(controller.model == "Samsung SSD 960 EVO 250GB", "the model without its spaces");
	check(controller.namespaces == 1 && controller.most_pages == 512, "namespaces, 2MB a command");
	page[77] = 0;
	check(nvme::identify::controller_facts(nvme::identify::Page{page}).most_pages == 0, "no limit");

	std::uint8_t space[nvme::identify::BYTES] = {};
	const auto facts = [&space] { return nvme::identify::namespace_facts(nvme::identify::Page{space}); };
	space[128 + 2] = 9;
	check(!facts(), "an empty namespace");
	const std::uint64_t blocks = 488397168;
	std::memcpy(space, &blocks, sizeof(blocks));
	check(facts() && facts()->blocks == blocks && facts()->block_bits == 9, "512-byte blocks");
	space[26] = 1;
	space[128 + 4 + 2] = 12;
	check(facts() && facts()->block_bits == 12, "the second format, 4096-byte blocks");
	space[128 + 4] = 8;
	check(!facts(), "blocks with metadata");
	space[128 + 4] = 0;
	space[29] = 1;
	check(!facts(), "protection information");
	space[29] = 0;
	space[26] = 1 << 5 | 1;	// format 17
	space[128 + 17 * 4 + 2] = 9;
	check(facts() && facts()->block_bits == 9, "a format past the 16th");
}

// Every sector asked is read once, in order, whatever the block size
void check_pieces()
{
	bool is_right = true;
	for (const std::uint32_t bits : {9u, 12u, 16u}) {
		for (const std::uint32_t most : {4096u, 8192u, 65536u}) {
			if (most < 1u << bits) {
				continue;
			}
			for (std::uint64_t sector = 0; sector < 20; ++sector) {
				for (std::uint32_t count = 1; count < 300; ++count) {
					auto at = sector;
					auto left = count;
					while (left > 0) {
						const auto piece = nvme::transfer::first_piece(at, left, bits, most);
						const std::uint64_t bytes = std::uint64_t{piece.blocks} << bits;
						if (piece.sectors == 0 || piece.sectors > left || bytes > most
							|| (piece.block << bits) + piece.skipped != at * 512
							|| piece.skipped + piece.sectors * 512u > bytes) {
							is_right = false;
							break;
						}
						at += piece.sectors;
						left -= piece.sectors;
					}
				}
			}
		}
	}
	check(is_right, "requests as commands");
}

void check_places()
{
	std::uint64_t list[512] = {};
	const auto one = nvme::transfer::places_of(0x10000, 512, list, 0x9000);
	check(one.first == 0x10000 && one.second == 0, "one page");
	const auto two = nvme::transfer::places_of(0x10000, 4097, list, 0x9000);
	check(two.second == 0x11000 && list[0] == 0, "two pages");
	const auto more = nvme::transfer::places_of(0x10000, 65536, list, 0x9000);
	check(more.second == 0x9000 && list[0] == 0x11000 && list[14] == 0x1F000 && list[15] == 0, "a list of pages");
}

void check_capabilities()
{
	// 1024 entries, 30 s, doorbells 8 apart, NVM commands, pages from 4KB on
	const auto found = nvme::capabilities_of(std::uint64_t{1} << 37 | std::uint64_t{1} << 32 | 60u << 24 | 1023);
	check(found.most_entries == 1024 && found.timeout_ms == 30000 && found.doorbell_distance == 8, "capabilities");
	check(found.has_4kb_pages && found.has_nvm_commands, "4KB pages, NVM commands");
}

} // namespace

int main()
{
	check_identify();
	check_pieces();
	check_places();
	check_capabilities();
	std::printf("nvme: %d checks, %d failed\n", checks, failed);
	return failed == 0 ? 0 : 1;
}
