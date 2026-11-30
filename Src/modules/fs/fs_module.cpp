// The ring 0 module fs: files for programs (interface: qos/modules/fs.h).
// QKernel loads it from the file fs. Its init() keeps the list of boot
// files the kernel hands it (module_api::Environment); the files' memory
// is the kernel's, readable in ring 0 from every address space.
#include "qos/modules/fs.h"
#include "qos/module_api.h"

#include <cstdint>
#include <string_view>

namespace fs::detail {

// From init(); the module's .bss
const qos::BootFile *files;
std::uint32_t file_count;

std::uint32_t init(const qos::module_api::Environment &environment)
{
	files = environment.files;
	file_count = environment.file_count;
	return 0;
}

} // namespace fs::detail

bool fs::exists(const std::string_view path)
{
	for (std::uint32_t i = 0; i < detail::file_count; ++i) {
		if (detail::files[i].name_view() == path) {
			return true;
		}
	}
	return false;
}

namespace fs::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<fs::exists>("exists"),
};

} // namespace fs::detail

QOS_MODULE("fs", fs::detail::EXPORTS, fs::detail::init, 0);
