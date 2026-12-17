// A HID device's description of its reports (see report_descriptor.h)
#include "report_descriptor.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace usb::hid::detail {

constexpr std::uint32_t CONSUMER_PAGE = 0x0C;
constexpr std::uint32_t MOST_BITS = 32;			// of a value
constexpr std::uint32_t MOST_REPORT_BITS = 1024 * 8;	// more is nonsense

// An item's first byte without its size (bits 0-1): tag and type
enum Item : std::uint8_t {
	INPUT = 0x80,
	OUTPUT = 0x90,
	COLLECTION = 0xA0,
	FEATURE = 0xB0,
	END_COLLECTION = 0xC0,
	USAGE_PAGE = 0x04,
	LOGICAL_LOWEST = 0x14,
	REPORT_SIZE = 0x74,
	REPORT_NUMBER = 0x84,
	REPORT_COUNT = 0x94,
	PUSH = 0xA4,
	POP = 0xB4,
	USAGE = 0x08,
	USAGE_FIRST = 0x18,
	USAGE_LAST = 0x28,
};
constexpr std::uint8_t LONG_ITEM = 0xFE;

// An input's bits
constexpr std::uint32_t CONSTANT = 1u << 0;	// only to fill up
constexpr std::uint32_t VARIABLE = 1u << 1;	// each value a key, else a list

// bits (at most 32) of bytes from first_bit on, the lowest first
std::uint32_t value_at(const std::span<const std::uint8_t> bytes, const std::uint32_t first_bit, const std::uint32_t bits)
{
	std::uint32_t value = 0;
	for (std::uint32_t i = 0; i < bits; ++i) {
		const auto bit = first_bit + i;
		value |= (bytes[bit / 8] >> (bit % 8) & 1u) << i;
	}
	return value;
}

} // namespace usb::hid::detail

namespace usb::hid {

// Goes through the items; what they set stays until the next (global), or
// until the next input, output, feature or collection (local)
class ConsumerKeys::Reader {
public:
	explicit Reader(ConsumerKeys &keys) : keys_{keys} {}

	// item with its value; false: nonsense
	bool take(const std::uint8_t item, const std::uint32_t value, const std::uint32_t size)
	{
		switch (item) {
		case detail::USAGE_PAGE:
			global_.page = value;
			break;
		case detail::LOGICAL_LOWEST:
			global_.lowest = size == 1 ? static_cast<std::int8_t>(value)
				: size == 2 ? static_cast<std::int16_t>(value) : static_cast<std::int32_t>(value);
			break;
		case detail::REPORT_SIZE:
			global_.bits = value;
			break;
		case detail::REPORT_COUNT:
			global_.count = value;
			break;
		case detail::REPORT_NUMBER:
			global_.report = static_cast<std::uint8_t>(value);
			keys_.has_numbers_ = true;
			break;
		case detail::PUSH:
			pushed_.push_back(global_);
			break;
		case detail::POP:
			if (pushed_.empty()) {
				return false;
			}
			global_ = pushed_.back();
			pushed_.pop_back();
			break;
		case detail::USAGE:
			usages_.push_back({with_page(value, size), with_page(value, size)});
			break;
		case detail::USAGE_FIRST:
			first_ = with_page(value, size);
			break;
		case detail::USAGE_LAST:
			usages_.push_back({first_, with_page(value, size)});
			break;
		case detail::INPUT:
			if (!take_input(value)) {
				return false;
			}
			usages_.clear();
			break;
		case detail::OUTPUT:
		case detail::FEATURE:
		case detail::COLLECTION:
		case detail::END_COLLECTION:
			usages_.clear();
			break;
		default:
			break;	// units, the physical range, texts, ...
		}
		return true;
	}

private:
	struct Global {
		std::uint32_t page = 0;
		std::int32_t lowest = 0;
		std::uint32_t bits = 0;
		std::uint32_t count = 0;
		std::uint8_t report = 0;
	};

	std::uint32_t with_page(const std::uint32_t usage, const std::uint32_t size) const
	{
		return size == 4 ? usage : global_.page << 16 | usage;
	}

	// The bits the inputs of the present report take so far
	std::uint32_t &used_bits()
	{
		const auto found = std::ranges::find(used_, global_.report, &std::pair<std::uint8_t, std::uint32_t>::first);
		return found != used_.end() ? found->second : used_.emplace_back(global_.report, 0u).second;
	}

	bool take_input(const std::uint32_t kind)
	{
		if (global_.bits > detail::MOST_REPORT_BITS || global_.count > detail::MOST_REPORT_BITS) {
			return false;
		}
		auto &used = used_bits();
		const auto first_bit = used;
		used += global_.bits * global_.count;
		if (used > detail::MOST_REPORT_BITS) {
			return false;
		}
		const bool is_consumer = std::ranges::any_of(usages_,
			[](const Usages &usages) { return usages.first >> 16 == detail::CONSUMER_PAGE; });
		if ((kind & detail::CONSTANT) == 0 && is_consumer && global_.bits != 0 && global_.bits <= detail::MOST_BITS) {
			keys_.fields_.push_back(Field{global_.report, (kind & detail::VARIABLE) == 0, first_bit, global_.bits,
				global_.count, global_.lowest, usages_});
		}
		return true;
	}

	ConsumerKeys &keys_;
	Global global_;
	std::vector<Global> pushed_;
	std::vector<Usages> usages_;
	std::uint32_t first_ = 0;
	std::vector<std::pair<std::uint8_t, std::uint32_t>> used_;
};

ConsumerKeys ConsumerKeys::read(const std::span<const std::uint8_t> descriptor)
{
	ConsumerKeys keys;
	Reader reader{keys};
	for (std::size_t at = 0; at < descriptor.size();) {
		const auto head = descriptor[at];
		if (head == detail::LONG_ITEM) {	// its size, a tag, the data: nobody uses them
			if (at + 1 >= descriptor.size()) {
				return {};
			}
			at += 3u + descriptor[at + 1];
			continue;
		}
		const std::uint32_t size = (head & 3) == 3 ? 4 : head & 3;
		if (at + 1 + size > descriptor.size()) {
			return {};
		}
		std::uint32_t value = 0;
		for (std::uint32_t i = 0; i < size; ++i) {
			value |= std::uint32_t{descriptor[at + 1 + i]} << (8 * i);
		}
		if (!reader.take(static_cast<std::uint8_t>(head & ~3u), value, size)) {
			return {};
		}
		at += 1 + size;
	}
	return keys;
}

// The usage of the index-th value; 0 if it has none or isn't the consumer page's
std::uint16_t ConsumerKeys::key_of(const Field &field, std::uint32_t index)
{
	for (const auto &usages : field.usages) {
		if (usages.last < usages.first) {
			continue;
		}
		const auto count = usages.last - usages.first;
		if (index <= count) {
			const auto usage = usages.first + index;
			return usage >> 16 == detail::CONSUMER_PAGE ? static_cast<std::uint16_t>(usage) : 0;
		}
		index -= count + 1;
	}
	return 0;
}

bool ConsumerKeys::held_in(std::span<const std::uint8_t> report, std::vector<std::uint16_t> &held) const
{
	held.clear();
	if (report.empty()) {
		return false;
	}
	std::uint8_t number = 0;
	if (has_numbers_) {
		number = report.front();
		report = report.subspan(1);
	}
	bool is_about_them = false;
	for (const auto &field : fields_) {
		if (field.report != number || field.first_bit + field.bits * field.count > report.size() * 8) {
			continue;
		}
		is_about_them = true;
		for (std::uint32_t i = 0; i < field.count; ++i) {
			const auto value = detail::value_at(report, field.first_bit + i * field.bits, field.bits);
			std::uint16_t key = 0;
			if (!field.is_list) {
				key = value != 0 ? key_of(field, i) : 0;
			} else if (value >= static_cast<std::uint32_t>(field.lowest)) {
				key = key_of(field, value - static_cast<std::uint32_t>(field.lowest));
			}
			if (key != 0 && !std::ranges::contains(held, key)) {
				held.push_back(key);
			}
		}
	}
	return is_about_them;
}

} // namespace usb::hid
