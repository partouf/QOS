// The ring 0 module fs: files for programs (interface: qos/modules/fs.h).
// QKernel loads it from the file fs. Its init() keeps the list of boot
// files the kernel hands it (module_api::Environment); the files' memory
// is the kernel's, readable in ring 0 from every address space.
#include "qos/modules/fs.h"
#include "qos/memory.h"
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

// The boot file with this name, nullptr if there is none
const qos::BootFile *find(const std::string_view path)
{
	for (std::uint32_t i = 0; i < file_count; ++i) {
		if (files[i].name_view() == path) {
			return &files[i];
		}
	}
	return nullptr;
}

} // namespace fs::detail

bool fs::exists(const std::string_view path)
{
	return detail::find(path) != nullptr;
}

// Only files so far: the boot files have no directories
fs::Type fs::type(const std::string_view path)
{
	return detail::find(path) != nullptr ? Type::REGULAR : Type::NOT_FOUND;
}

std::uint32_t fs::size(const std::string_view path)
{
	const auto *file = detail::find(path);
	return file != nullptr ? file->size : NO_SIZE;
}

// Only the root so far: the boot files, in the order stage 2 loaded them
bool fs::entry(const std::string_view directory, const std::uint32_t index, const std::span<char> out)
{
	if (out.size() != sizeof(Entry) || !directory.empty() || index >= detail::file_count) {
		return false;
	}
	const auto &file = detail::files[index];
	const auto text = file.name_view();
	Entry result{};
	result.type = Type::REGULAR;
	result.size = file.size;
	result.name_length = text.size();
	memcpy(result.name, text.data(), text.size() < sizeof(result.name) ? text.size() : sizeof(result.name));
	memcpy(out.data(), &result, sizeof(result));	// the program's buffer need not be aligned
	return true;
}

namespace fs::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<fs::exists>("exists"),
	qos::module_api::export_function<fs::type>("type"),
	qos::module_api::export_function<fs::size>("size"),
	qos::module_api::export_function<static_cast<bool (*)(std::string_view, std::uint32_t, std::span<char>)>(fs::entry)>("entry"),
};

} // namespace fs::detail

QOS_MODULE("fs", fs::detail::EXPORTS, fs::detail::init, 0);
