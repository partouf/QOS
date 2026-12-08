// jsontest: sajson (third_party/sajson: one header, parses in place, no
// exceptions) on QOS. Reads a document's members by name and checks them,
// checks that broken documents are refused with a line and column, walks
// a document of unknown shape, and times parsing an array of 10000
// records with each allocation strategy. With arguments, each file is
// walked instead. Exits with 0 when every check passes (or every file
// parses), 1 otherwise.
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <sajson.h>

#include <time.h>

#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace jsontest::detail {

constexpr std::string_view book_document = R"({
	"title": "Operating Systems: Design and Implementation",
	"year": 1987,
	"price": 59.95,
	"available": true,
	"authors": ["Andrew S. Tanenbaum", "Albert S. Woodhull"],
	"publisher": { "name": "Prentice Hall", "city": "Englewood Cliffs" },
	"escapes": "tab\there, quote \", euro €",
	"nothing": null
})";

constexpr std::string_view mixed_document = R"({
	"name": "qos", "cores": 6, "ratio": 0.5, "smp": true, "nothing": null,
	"modules": ["ata", "fs", {"net": ["e1000", "r8169"]}], "empty": {}
})";

constexpr int record_count = 10000;

int failures = 0;

void check(const bool is_correct, const std::string_view what)
{
	qos::runtime::println("  {} {}", is_correct ? "ok  " : "FAIL", what);
	if (!is_correct) {
		++failures;
	}
}

// sajson parses in place: it writes into the text it gets (unescaped
// strings, its own tables), so each parse gets a copy
sajson::document parse(std::string &text)
{
	return sajson::parse(sajson::dynamic_allocation(), sajson::mutable_string_view(text.size(), text.data()));
}

std::string_view string_of(const sajson::value &value)
{
	return {value.as_cstring(), value.get_string_length()};
}

std::optional<sajson::value> member(const sajson::value &object, const std::string_view name)
{
	const sajson::string key(name.data(), name.size());
	if (object.get_type() != sajson::TYPE_OBJECT || object.find_object_key(key) == object.get_length()) {
		return std::nullopt;
	}
	return object.get_value_of_key(key);
}

struct ValueCounts {
	int objects = 0;
	int arrays = 0;
	int strings = 0;
	int numbers = 0;
	int bools = 0;
	int nulls = 0;
	int deepest = 0;
};

void count_values(const sajson::value &value, const int depth, ValueCounts &counts)
{
	if (depth > counts.deepest) {
		counts.deepest = depth;
	}
	switch (value.get_type()) {
	case sajson::TYPE_OBJECT:
		++counts.objects;
		for (std::size_t i = 0; i < value.get_length(); ++i) {
			count_values(value.get_object_value(i), depth + 1, counts);
		}
		break;
	case sajson::TYPE_ARRAY:
		++counts.arrays;
		for (std::size_t i = 0; i < value.get_length(); ++i) {
			count_values(value.get_array_element(i), depth + 1, counts);
		}
		break;
	case sajson::TYPE_STRING:
		++counts.strings;
		break;
	case sajson::TYPE_INTEGER:
	case sajson::TYPE_DOUBLE:
		++counts.numbers;
		break;
	case sajson::TYPE_TRUE:
	case sajson::TYPE_FALSE:
		++counts.bools;
		break;
	case sajson::TYPE_NULL:
		++counts.nulls;
		break;
	}
}

std::uint64_t now_microseconds()
{
	timespec time{};
	clock_gettime(CLOCK_MONOTONIC, &time);
	return static_cast<std::uint64_t>(time.tv_sec) * 1000000 + static_cast<std::uint64_t>(time.tv_nsec) / 1000;
}

void test_book()
{
	qos::runtime::println("jsontest: a document's members by name");
	std::string text(book_document);
	const auto document = parse(text);
	check(document.is_valid(), "parses");
	if (!document.is_valid()) {
		return;
	}
	const auto root = document.get_root();
	const auto title = member(root, "title");
	check(title && title->get_type() == sajson::TYPE_STRING
			&& string_of(*title) == "Operating Systems: Design and Implementation",
		"title");
	const auto year = member(root, "year");
	check(year && year->get_type() == sajson::TYPE_INTEGER && year->get_integer_value() == 1987, "year");
	const auto price = member(root, "price");
	check(price && price->get_type() == sajson::TYPE_DOUBLE && price->get_double_value() > 59.949
			&& price->get_double_value() < 59.951,
		"price");
	const auto available = member(root, "available");
	check(available && available->get_type() == sajson::TYPE_TRUE, "available");
	const auto authors = member(root, "authors");
	check(authors && authors->get_type() == sajson::TYPE_ARRAY && authors->get_length() == 2
			&& string_of(authors->get_array_element(0)) == "Andrew S. Tanenbaum"
			&& string_of(authors->get_array_element(1)) == "Albert S. Woodhull",
		"authors");
	const auto publisher = member(root, "publisher");
	const auto city = publisher ? member(*publisher, "city") : std::nullopt;
	check(city && string_of(*city) == "Englewood Cliffs", "publisher.city");
	const auto escapes = member(root, "escapes");
	check(escapes && string_of(*escapes) == "tab\there, quote \", euro \xe2\x82\xac", "escapes unescaped");
	const auto nothing = member(root, "nothing");
	check(nothing && nothing->get_type() == sajson::TYPE_NULL, "null");
	check(!member(root, "isbn"), "a missing member");
}

void test_errors()
{
	qos::runtime::println("jsontest: broken documents are refused");
	const std::string_view broken[] = {
		R"({"a": 1,})",
		"[1, 2",
		"{\n  \"a\": tru\n}",
		R"({"a": "no end)",
		R"(["\x"])",
		"",
	};
	for (const std::string_view document : broken) {
		std::string text(document);
		const auto parsed = parse(text);
		check(!parsed.is_valid(), "refused");
		if (!parsed.is_valid()) {
			qos::runtime::println("         line {}, column {}: {}", parsed.get_error_line(),
				parsed.get_error_column(), parsed.get_error_message_as_cstring());
		}
	}
}

void test_unknown_shape()
{
	qos::runtime::println("jsontest: a document of unknown shape");
	std::string text(mixed_document);
	const auto document = parse(text);
	ValueCounts counts;
	if (document.is_valid()) {
		count_values(document.get_root(), 0, counts);
	}
	check(counts.objects == 3, "3 objects");
	check(counts.arrays == 2, "2 arrays");
	check(counts.strings == 5, "5 strings (member names are not values)");
	check(counts.numbers == 2, "2 numbers");
	check(counts.bools == 1 && counts.nulls == 1, "1 bool, 1 null");
	check(counts.deepest == 4, "4 levels deep");
}

std::string records_document()
{
	std::string text = "[";
	for (int i = 0; i < record_count; ++i) {
		text += fmt::format(R"({}{{"id": {}, "name": "record {}", "value": {}, "active": {}, "samples": [{}, {}, {}, 42]}})",
			i == 0 ? "" : ",\n", i, i, i * 0.25, i % 3 == 0, i, -i, i * 7);
	}
	text += "]";
	return text;
}

// true if every record is as records_document() wrote it
bool has_every_record(const sajson::value &root)
{
	if (root.get_type() != sajson::TYPE_ARRAY || root.get_length() != record_count) {
		return false;
	}
	for (int i = 0; i < record_count; ++i) {
		const auto record = root.get_array_element(static_cast<std::size_t>(i));
		const auto id = member(record, "id");
		const auto name = member(record, "name");
		const auto value = member(record, "value");
		const auto active = member(record, "active");
		const auto samples = member(record, "samples");
		if (!id || id->get_integer_value() != i || !name || string_of(*name) != fmt::format("record {}", i) || !value
			|| value->get_number_value() != i * 0.25 || !active
			|| (active->get_type() == sajson::TYPE_TRUE) != (i % 3 == 0) || !samples || samples->get_length() != 4
			|| samples->get_array_element(2).get_integer_value() != i * 7) {
			return false;
		}
	}
	return true;
}

template <typename AllocationStrategy>
void time_parse(const std::string_view strategy_name, const AllocationStrategy &strategy, const std::string &records)
{
	std::string text = records;
	const auto start = now_microseconds();
	const auto document = sajson::parse(strategy, sajson::mutable_string_view(text.size(), text.data()));
	const auto parse_time = now_microseconds() - start;
	qos::runtime::println("  {:<18} {:>7} us ({:.1f} MB/s)", strategy_name, parse_time,
		parse_time == 0 ? 0.0 : static_cast<double>(records.size()) / static_cast<double>(parse_time));
	check(document.is_valid() && has_every_record(document.get_root()), "every record as written");
}

void test_speed()
{
	const std::string records = records_document();
	qos::runtime::println("jsontest: {} records, {} bytes", record_count, records.size());
	time_parse("dynamic_allocation", sajson::dynamic_allocation(), records);
	time_parse("single_allocation", sajson::single_allocation(), records);
	std::vector<std::size_t> buffer(records.size());
	time_parse("bounded_allocation", sajson::bounded_allocation(buffer.data(), buffer.size()), records);
}

std::optional<std::string> read_file(const std::string_view path)
{
	std::FILE *file = std::fopen(std::string(path).c_str(), "rb");
	if (file == nullptr) {
		return std::nullopt;
	}
	std::string contents;
	char buffer[4096];
	std::size_t count = 0;
	while ((count = std::fread(buffer, 1, sizeof(buffer), file)) > 0) {
		contents.append(buffer, count);
	}
	std::fclose(file);
	return contents;
}

int walk_files()
{
	int result = 0;
	for (const std::string_view path : qos::runtime::arguments()) {
		auto contents = read_file(path);
		if (!contents) {
			qos::runtime::println("jsontest: can't read {}", path);
			result = 1;
			continue;
		}
		const auto document = parse(*contents);
		if (!document.is_valid()) {
			qos::runtime::println("{}: line {}, column {}: {}", path, document.get_error_line(),
				document.get_error_column(), document.get_error_message_as_cstring());
			result = 1;
			continue;
		}
		ValueCounts counts;
		count_values(document.get_root(), 0, counts);
		qos::runtime::println("{}: {} objects, {} arrays, {} strings, {} numbers, {} bools, {} nulls, {} deep", path,
			counts.objects, counts.arrays, counts.strings, counts.numbers, counts.bools, counts.nulls,
			counts.deepest);
	}
	return result;
}

}	// namespace jsontest::detail

int main()
{
	if (!qos::runtime::arguments().empty()) {
		return jsontest::detail::walk_files();
	}
	jsontest::detail::test_book();
	jsontest::detail::test_errors();
	jsontest::detail::test_unknown_shape();
	jsontest::detail::test_speed();
	qos::runtime::println("jsontest: {}", jsontest::detail::failures == 0 ? "all checks passed" : "checks failed");
	return jsontest::detail::failures == 0 ? 0 : 1;
}
