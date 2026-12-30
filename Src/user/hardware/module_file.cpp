// A module's file (see module_file.h)
#include "module_file.h"

#include <cstring>
#include <string_view>
#include <utility>

namespace hardware::detail {

constexpr std::uint8_t CLASS_64 = 2;
constexpr std::size_t CLASS = 4;	// in e_ident
constexpr std::uint32_t SHT_DYNAMIC = 6;
constexpr std::uint64_t DT_NEEDED = 1;

// Where the fields are in ELF's two widths
struct Layout {
	std::size_t header_size;
	std::size_t section_table;	// e_shoff (a word)
	std::size_t section_count;	// e_shnum; e_shstrndx is behind it
	std::size_t section_size;
	std::size_t offset;	// sh_offset, sh_size (words)
	std::size_t link;
	std::size_t word;
};
constexpr Layout LAYOUT_32{52, 32, 48, 40, 16, 24, 4};
constexpr Layout LAYOUT_64{64, 40, 60, 64, 24, 40, 8};

struct Section {
	std::uint32_t name;
	std::uint32_t type;
	std::uint32_t link;
	std::span<const std::uint8_t> content;
};

class Elf {
public:
	explicit Elf(const std::span<const std::uint8_t> file)
		: file_{file}, layout_{file.size() > CLASS && file[CLASS] == CLASS_64 ? LAYOUT_64 : LAYOUT_32}
	{
	}

	bool is_valid() const
	{
		constexpr std::string_view MAGIC = "\x7F" "ELF";
		return file_.size() >= layout_.header_size && std::memcmp(file_.data(), MAGIC.data(), MAGIC.size()) == 0;
	}
	std::uint32_t section_count() const { return number<std::uint16_t>(file_, layout_.section_count).value_or(0); }
	std::uint32_t names_section() const { return number<std::uint16_t>(file_, layout_.section_count + 2).value_or(0); }
	std::size_t word_size() const { return layout_.word; }

	std::optional<Section> section(const std::uint32_t index) const
	{
		const auto table = word(file_, layout_.section_table);
		if (index >= section_count() || !table || *table > file_.size()) {
			return std::nullopt;
		}
		const auto entries = file_.subspan(*table);
		if (entries.size() < (std::size_t{index} + 1) * layout_.section_size) {
			return std::nullopt;
		}
		const auto entry = entries.subspan(index * layout_.section_size, layout_.section_size);
		const auto name = number<std::uint32_t>(entry, 0);
		const auto type = number<std::uint32_t>(entry, 4);
		const auto link = number<std::uint32_t>(entry, layout_.link);
		const auto offset = word(entry, layout_.offset);
		const auto size = word(entry, layout_.offset + layout_.word);
		if (!name || !type || !link || !offset || !size) {
			return std::nullopt;
		}
		constexpr std::uint32_t SHT_NOBITS = 8;	// nothing in the file
		if (*type == SHT_NOBITS) {
			return Section{*name, *type, *link, {}};
		}
		if (*offset > file_.size() || *size > file_.size() - *offset) {
			return std::nullopt;
		}
		return Section{*name, *type, *link, file_.subspan(*offset, *size)};
	}

	std::optional<std::uint64_t> word(const std::span<const std::uint8_t> bytes, const std::size_t at) const
	{
		if (layout_.word == 8) {
			return number<std::uint64_t>(bytes, at);
		}
		return number<std::uint32_t>(bytes, at);
	}

private:
	template <typename Number>
	static std::optional<Number> number(const std::span<const std::uint8_t> bytes, const std::size_t at)
	{
		Number value{};
		if (at > bytes.size() || bytes.size() - at < sizeof(value)) {
			return std::nullopt;
		}
		std::memcpy(&value, bytes.data() + at, sizeof(value));
		return value;
	}

	std::span<const std::uint8_t> file_;
	const Layout &layout_;
};

std::string_view text_at(const std::span<const std::uint8_t> texts, const std::uint64_t at)
{
	if (at >= texts.size()) {
		return {};
	}
	const std::string_view rest{reinterpret_cast<const char *>(texts.data() + at), static_cast<std::size_t>(texts.size() - at)};
	return rest.substr(0, rest.find('\0'));
}

std::vector<qos::hardware::Line> lines_in(const std::span<const std::uint8_t> content)
{
	std::vector<qos::hardware::Line> lines;
	for (std::size_t at = 0; content.size() - at >= sizeof(qos::hardware::Line); at += sizeof(qos::hardware::Line)) {
		qos::hardware::Line line = qos::hardware::not_listed("");
		std::memcpy(&line, content.data() + at, sizeof(line));
		line.label.text[sizeof(line.label.text) - 1] = '\0';
		lines.push_back(line);
	}
	return lines;
}

std::vector<std::string> needed_in(const Elf &elf, const Section &dynamic)
{
	std::vector<std::string> needed;
	const auto names = elf.section(dynamic.link);
	if (!names) {
		return needed;
	}
	const auto entry_size = 2 * elf.word_size();
	for (std::size_t at = 0; dynamic.content.size() - at >= entry_size; at += entry_size) {
		if (elf.word(dynamic.content, at) != DT_NEEDED) {
			continue;
		}
		const auto name = text_at(names->content, elf.word(dynamic.content, at + elf.word_size()).value_or(0));
		if (!name.empty()) {
			needed.emplace_back(name);
		}
	}
	return needed;
}

} // namespace hardware::detail

namespace hardware {

std::optional<Module> module_of(std::string name, const std::span<const std::uint8_t> file)
{
	const detail::Elf elf{file};
	if (!elf.is_valid()) {
		return std::nullopt;
	}
	const auto names = elf.section(elf.names_section());
	if (!names) {
		return std::nullopt;
	}
	Module module{.name = std::move(name), .size = file.size()};
	for (std::uint32_t index = 0; index < elf.section_count(); ++index) {
		const auto section = elf.section(index);
		if (!section) {
			return std::nullopt;
		}
		if (section->type == detail::SHT_DYNAMIC) {
			module.needs = detail::needed_in(elf, *section);
		} else if (detail::text_at(names->content, section->name) == qos::hardware::SECTION) {
			module.lines = detail::lines_in(section->content);
		}
	}
	return module;
}

std::vector<Module> drivers_of(const std::span<const std::uint8_t> file)
{
	constexpr std::size_t NAME_BYTES = 16;
	constexpr std::size_t RECORD = NAME_BYTES + sizeof(qos::hardware::Line);
	std::vector<Module> drivers;
	for (std::size_t at = 0; file.size() - at >= RECORD; at += RECORD) {
		const auto name = detail::text_at(file.subspan(at, NAME_BYTES), 0);
		if (drivers.empty() || drivers.back().name != name) {
			drivers.push_back({.name = std::string{name}, .is_installed = false});
		}
		drivers.back().lines.push_back(detail::lines_in(file.subspan(at + NAME_BYTES, sizeof(qos::hardware::Line))).front());
	}
	return drivers;
}

} // namespace hardware
