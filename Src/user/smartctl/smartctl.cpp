// smartctl [DISK]: what each disk (or disk number DISK) says about itself
// (ata::report): model, serial, firmware, size and features from
// IDENTIFY, then SMART: the disk's own verdict (RETURN STATUS) and its
// attribute table with the thresholds, a line per attribute (names as most
// vendors use the numbers; what the raw value means is the vendor's).
// Only reads. Exit code 0: every disk that answered is healthy; 1: one
// reports a threshold exceeded, or an attribute at or below its threshold;
// 2: no disk answered (IDE disks can't be asked yet).
// An NVMe disk has a health log instead (ata::Report::NVME_HEALTH).
#include "qos/modules/ata.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <optional>
#include <span>
#include <string_view>

using namespace std::literals;

namespace smartctl::detail {

constexpr int HEALTHY = 0;
constexpr int FAILING = 1;
constexpr int NO_ANSWER = 2;

constexpr std::uint32_t ATTRIBUTES = 30;	// entries in the SMART data and thresholds, from byte 2
constexpr std::uint32_t ATTRIBUTE_SIZE = 12;

struct AttributeName {
	std::uint8_t id;
	std::string_view name;
};

constexpr AttributeName ATTRIBUTE_NAMES[] = {
	{1, "read error rate"}, {3, "spin-up time"}, {4, "start/stop count"}, {5, "reallocated sectors"},
	{7, "seek error rate"}, {9, "power-on hours"}, {10, "spin retries"}, {12, "power cycles"},
	{170, "reserved blocks"}, {171, "program fails"}, {172, "erase fails"}, {173, "wear levelling"},
	{174, "unexpected power loss"}, {177, "wear range delta"}, {181, "program fails"}, {182, "erase fails"},
	{183, "runtime bad blocks"}, {184, "end-to-end errors"}, {187, "uncorrectable errors"}, {188, "command timeouts"},
	{190, "airflow temperature"}, {192, "power-off retracts"}, {193, "load cycles"}, {194, "temperature"},
	{195, "ECC recovered"}, {196, "reallocation events"}, {197, "pending sectors"}, {198, "offline uncorrectable"},
	{199, "CRC errors"}, {231, "life left"}, {232, "available reserved space"}, {233, "media wearout"},
	{241, "LBAs written"}, {242, "LBAs read"},
};

std::string_view attribute_name(const std::uint8_t id)
{
	const auto *found = std::ranges::find(ATTRIBUTE_NAMES, id, &AttributeName::id);
	return found != std::end(ATTRIBUTE_NAMES) ? found->name : "(vendor's)"sv;
}

// IDENTIFY's word index
std::uint16_t word(const std::span<const std::uint8_t> identify, const std::uint32_t index)
{
	return static_cast<std::uint16_t>(identify[2 * index] | identify[2 * index + 1] << 8);
}

// IDENTIFY's text in words first .. last - 1 (two characters a word, high
// byte first), without the spaces around it, into text
std::string_view identify_text(const std::span<const std::uint8_t> identify, const std::uint32_t first,
	const std::uint32_t last, std::span<char> text)
{
	std::uint32_t length = 0;
	for (std::uint32_t i = first; i < last && length + 2 <= text.size(); ++i) {
		text[length++] = static_cast<char>(word(identify, i) >> 8);
		text[length++] = static_cast<char>(word(identify, i));
	}
	std::string_view view{text.data(), length};
	while (!view.empty() && (view.front() == ' ' || view.front() == '\0')) {
		view.remove_prefix(1);
	}
	while (!view.empty() && (view.back() == ' ' || view.back() == '\0')) {
		view.remove_suffix(1);
	}
	return view;
}

std::string_view yes_no(const bool is_yes)
{
	return is_yes ? "yes"sv : "no"sv;
}

// The disk's IDENTIFY lines; false if it didn't answer
bool print_identity(const ata::Disk disk, const std::uint32_t number)
{
	std::uint8_t identify[ata::REPORT_SIZE];
	if (ata::report(disk, ata::Report::IDENTIFY, std::as_writable_bytes(std::span{identify})) != ata::REPORT_SIZE) {
		return false;
	}
	char model[40];
	char serial[20];
	char firmware[8];
	const auto sectors = static_cast<std::uint64_t>(word(identify, 100)) | static_cast<std::uint64_t>(word(identify, 101)) << 16
		| static_cast<std::uint64_t>(word(identify, 102)) << 32;
	qos::runtime::println("disk {}: {}", number, identify_text(identify, 27, 47, model));
	qos::runtime::println("  serial {}, firmware {}, {} sectors ({}GB)", identify_text(identify, 10, 20, serial),
		identify_text(identify, 23, 27, firmware), sectors, sectors * 512 / 1000000000);
	constexpr std::uint16_t SMART_BIT = 1u << 0;	// words 82 (supported) and 85 (enabled)
	constexpr std::uint16_t WRITE_CACHE_BIT = 1u << 5;	// word 85
	constexpr std::uint16_t TRIM_BIT = 1u << 0;	// word 169
	qos::runtime::println("  SMART supported {}, enabled {}; write cache {}; TRIM {}",
		yes_no((word(identify, 82) & SMART_BIT) != 0), yes_no((word(identify, 85) & SMART_BIT) != 0),
		(word(identify, 85) & WRITE_CACHE_BIT) != 0 ? "on"sv : "off"sv, yes_no((word(identify, 169) & TRIM_BIT) != 0));
	return true;
}

// The SMART verdict and attributes; whether the disk looks healthy
bool print_smart(const ata::Disk disk)
{
	std::uint8_t status[ata::REPORT_SIZE];
	if (ata::report(disk, ata::Report::SMART_STATUS, std::as_writable_bytes(std::span{status})) != 1) {
		qos::runtime::println("  SMART: no answer");
		return true;
	}
	const bool is_exceeded = status[0] == ata::SMART_EXCEEDED;
	qos::runtime::println("  SMART health: {}", is_exceeded ? "FAILING (a threshold is exceeded)"sv : "PASSED"sv);
	std::uint8_t data[ata::REPORT_SIZE];
	std::uint8_t thresholds[ata::REPORT_SIZE];
	if (ata::report(disk, ata::Report::SMART_DATA, std::as_writable_bytes(std::span{data})) != ata::REPORT_SIZE) {
		qos::runtime::println("  SMART attributes: no answer");
		return !is_exceeded;
	}
	const bool has_thresholds = ata::report(disk, ata::Report::SMART_THRESHOLDS,
		std::as_writable_bytes(std::span{thresholds})) == ata::REPORT_SIZE;
	qos::runtime::println("  {:>3}  {:<24} {:>5} {:>5} {:>6}  raw", "id", "attribute", "value", "worst", "thresh");
	bool is_healthy = !is_exceeded;
	for (std::uint32_t i = 0; i < ATTRIBUTES; ++i) {
		const auto *entry = data + 2 + i * ATTRIBUTE_SIZE;
		const std::uint8_t id = entry[0];
		if (id == 0) {
			continue;
		}
		const std::uint8_t value = entry[3];
		const std::uint8_t worst = entry[4];
		std::uint64_t raw = 0;
		for (std::uint32_t b = 0; b < 6; ++b) {
			raw |= static_cast<std::uint64_t>(entry[5 + b]) << (8 * b);
		}
		std::uint8_t threshold = 0;
		if (has_thresholds) {
			for (std::uint32_t t = 0; t < ATTRIBUTES; ++t) {
				if (thresholds[2 + t * ATTRIBUTE_SIZE] == id) {
					threshold = thresholds[2 + t * ATTRIBUTE_SIZE + 1];
				}
			}
		}
		// a threshold of 0 never fails
		const bool is_failing = threshold != 0 && value <= threshold;
		const bool has_failed = threshold != 0 && worst <= threshold;
		is_healthy = is_healthy && !is_failing;
		qos::runtime::println("  {:>3}  {:<24} {:>5} {:>5} {:>6}  {}{}", id, attribute_name(id), value, worst, threshold, raw,
			is_failing ? "  FAILING NOW"sv : has_failed ? "  failed in the past"sv : ""sv);
	}
	return is_healthy;
}

// An NVMe disk's health (NVM Express Base Specification, 5.14.1.2);
// nothing if the disk isn't one or doesn't answer, else whether it is well
std::optional<bool> print_nvme(const ata::Disk disk, const std::uint32_t number)
{
	std::uint8_t log[ata::REPORT_SIZE];
	if (ata::report(disk, ata::Report::NVME_HEALTH, std::as_writable_bytes(std::span{log})) != ata::REPORT_SIZE) {
		return std::nullopt;
	}
	// The counters are 16 bytes; their lower 8 are plenty
	const auto counter = [&log](const std::uint32_t offset) {
		std::uint64_t value;
		std::memcpy(&value, log + offset, sizeof(value));
		return value;
	};
	constexpr std::int32_t KELVIN = 273;
	const auto warnings = log[0];
	const auto temperature = log[1] | log[2] << 8;
	char model[40];
	const auto length = ata::model(disk, model);
	qos::runtime::println("disk {}: {} (NVMe), {} sectors ({}GB)", number, std::string_view{model, std::min<std::size_t>(length, sizeof(model))},
		ata::sectors(disk), std::uint64_t{ata::sectors(disk)} * 512 / 1000000000);
	qos::runtime::println("  health: {}", warnings == 0 ? "PASSED"sv : "WARNING"sv);
	constexpr std::string_view WARNINGS[] = {"little spare space left", "temperature out of range", "its reliability is degraded",
		"it can only be read now", "the backup of its memory failed"};
	for (std::uint32_t bit = 0; bit < std::size(WARNINGS); ++bit) {
		if ((warnings & 1u << bit) != 0) {
			qos::runtime::println("    {}", WARNINGS[bit]);
		}
	}
	qos::runtime::println("  temperature {} C, spare {}% (at least {}%), used {}% of its life", temperature - KELVIN, log[3], log[4], log[5]);
	constexpr std::uint64_t UNIT = 512 * 1000;	// of the data counters
	qos::runtime::println("  read {}GB, written {}GB", counter(32) * UNIT / 1000000000, counter(48) * UNIT / 1000000000);
	qos::runtime::println("  power cycles {}, power-on hours {}, unsafe shutdowns {}, media errors {}, errors logged {}",
		counter(112), counter(128), counter(144), counter(160), counter(176));
	return warnings == 0;
}

} // namespace smartctl::detail

int main()
{
	namespace detail = smartctl::detail;
	const auto arguments = qos::runtime::arguments();
	std::uint32_t only = ata::DISKS;	// every disk
	if (arguments.size() > 0) {
		const auto text = arguments[0];
		if (std::from_chars(text.data(), text.data() + text.size(), only).ec != std::errc{} || only >= ata::DISKS) {
			qos::runtime::println("usage: smartctl [DISK] (a disk number below {})", ata::DISKS);
			return detail::NO_ANSWER;
		}
	}
	std::uint32_t answered = 0;
	bool is_healthy = true;
	for (std::uint32_t number = 0; number < ata::DISKS; ++number) {
		const auto disk = static_cast<ata::Disk>(number);
		if ((only != ata::DISKS && number != only) || ata::sectors(disk) == 0) {
			continue;
		}
		if (const auto is_well = detail::print_nvme(disk, number)) {
			++answered;
			is_healthy = *is_well && is_healthy;
			continue;
		}
		if (!detail::print_identity(disk, number)) {
			qos::runtime::println("disk {}: doesn't answer (IDE disks can't be asked yet)", number);
			continue;
		}
		++answered;
		is_healthy = detail::print_smart(disk) && is_healthy;
	}
	if (answered == 0) {
		if (only != ata::DISKS && ata::sectors(static_cast<ata::Disk>(only)) == 0) {
			qos::runtime::println("smartctl: no disk {}", only);
		} else if (only == ata::DISKS) {
			qos::runtime::println("smartctl: no disk answered");
		}
		return detail::NO_ANSWER;
	}
	return is_healthy ? detail::HEALTHY : detail::FAILING;
}
