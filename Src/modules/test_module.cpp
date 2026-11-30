// A first ring 0 module: self-contained, uses nothing from the kernel.
// QKernel loads it from the file TestMod into the module area and calls
// module_main(). The pointer table makes the linker emit R_386_RELATIVE
// relocations, so loading it also tests relocation.
#include <cstdint>

namespace {
const char *const WORDS[] = {"ring", "zero", "module"};
} // namespace

// Total length of WORDS: 4 + 4 + 6 = 14
extern "C" std::uint32_t module_main()
{
	std::uint32_t total = 0;
	for (const char *word : WORDS) {
		while (*word++ != '\0') {
			++total;
		}
	}
	return total;
}
