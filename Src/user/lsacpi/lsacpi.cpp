// lsacpi: the firmware's ACPI tables (QKernel's module acpi). Without
// arguments one line per table: number, signature, physical address,
// length, revision, OEM IDs and whether the checksum is right. With
// signatures, those tables: "lsacpi DSDT" prints the text in it (every run
// of 4 or more printable characters, which for the DSDT shows its device
// and method names), "lsacpi -x HPET" a hex dump. Exits with 0, or 1 if a
// table named doesn't exist.
#include "qos/modules/acpi.h"
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"
#include "qos/runtime/program.h"

#include <cstdint>
#include <span>
#include <string_view>

using namespace std::literals;

namespace lsacpi::detail {

constexpr std::uint32_t HEADER_SIZE = 36;	// skipped by the text: the list shows it
constexpr std::uint32_t FACS_HEADER_SIZE = 8;	// signature and length only
constexpr std::uint32_t MIN_RUN_LENGTH = 4;
constexpr std::uint32_t LINE_WIDTH = 78;

void list_tables()
{
	qos::runtime::println("  # SIG  ADDRESS     LENGTH REV  OEM    TABLE     CREATOR  CHECKSUM");
	acpi::Table table;
	for (std::uint32_t index = 0; acpi::table(index, table); ++index) {
		const bool has_header = (table.flags & acpi::HAS_HEADER) != 0;
		qos::runtime::print("{:>3} {} 0x{:08X} {:>6} {:>3}  {} {}  {}     {}\n", index, table.signature_view(), table.address,
			table.length, has_header ? table.revision : 0, table.oem_view(), table.oem_table_view(),
			table.creator_view(),
			!has_header ? "-"sv : (table.flags & acpi::CHECKSUM_OK) != 0 ? "ok"sv : "WRONG"sv);
	}
}

// Every run of MIN_RUN_LENGTH or more printable characters, separated by
// spaces, lines up to LINE_WIDTH
void print_text_runs(const acpi::Table &table)
{
	auto &out = qos::runtime::stream::out();
	char run[LINE_WIDTH];
	std::uint32_t run_length = 0;
	std::uint32_t column = 0;
	bool continues_long_run = false;	// the run already started on the line (longer than LINE_WIDTH)
	const auto end_run = [&] {
		if (run_length >= MIN_RUN_LENGTH || continues_long_run) {
			if (!continues_long_run && column + run_length + 1 > LINE_WIDTH) {
				out.write("\n"sv);
				column = 0;
			}
			out.write(std::string_view{run, run_length});
			out.write(" "sv);
			column += run_length + 1;
		}
		run_length = 0;
		continues_long_run = false;
	};
	char chunk[256];
	const std::uint32_t start = (table.flags & acpi::HAS_HEADER) != 0 ? HEADER_SIZE : FACS_HEADER_SIZE;
	for (std::uint32_t offset = start;;) {
		const auto count = acpi::read(table.index, offset, std::span<char>{chunk, sizeof(chunk)});
		if (count == 0 || count == acpi::NONE) {
			break;
		}
		for (std::uint32_t i = 0; i < count; ++i) {
			const auto c = static_cast<unsigned char>(chunk[i]);
			if (c < 0x20 || c >= 0x7F) {
				end_run();
				continue;
			}
			if (run_length == sizeof(run)) {	// a very long run: print it in pieces
				if (column != 0) {
					out.write("\n"sv);
				}
				out.write(std::string_view{run, run_length});
				out.write("\n"sv);
				column = 0;
				run_length = 0;
				continues_long_run = true;
			}
			run[run_length++] = static_cast<char>(c);
		}
		offset += count;
	}
	end_run();
	out.write("\n"sv);
}

// 16 bytes per line: offset, hex, the printable characters
void print_hex_dump(const acpi::Table &table)
{
	char bytes[16];
	for (std::uint32_t offset = 0;; offset += sizeof(bytes)) {
		const auto count = acpi::read(table.index, offset, std::span<char>{bytes, sizeof(bytes)});
		if (count == 0 || count == acpi::NONE) {
			break;
		}
		qos::runtime::print("{:04X} ", offset);
		for (std::uint32_t i = 0; i < sizeof(bytes); ++i) {
			if (i < count) {
				qos::runtime::print(" {:02X}", static_cast<unsigned char>(bytes[i]));
			} else {
				qos::runtime::print("   ");
			}
		}
		char shown[sizeof(bytes)];
		for (std::uint32_t i = 0; i < count; ++i) {
			const auto c = static_cast<unsigned char>(bytes[i]);
			shown[i] = c >= 0x20 && c < 0x7F ? static_cast<char>(c) : '.';
		}
		qos::runtime::print("  {}\n", std::string_view{shown, count});
	}
}

} // namespace lsacpi::detail

int main()
{
	const auto arguments = qos::runtime::arguments();
	if (arguments.empty()) {
		lsacpi::detail::list_tables();
		return 0;
	}
	bool hex_dump = false;
	bool all_found = true;
	for (const std::string_view argument : arguments) {
		if (argument == "-x"sv) {
			hex_dump = true;
			continue;
		}
		const auto index = acpi::find(argument);
		acpi::Table table;
		if (index == acpi::NONE || !acpi::table(index, table)) {
			qos::runtime::print(qos::runtime::stream::err(), "lsacpi: no table {}\n", argument);
			all_found = false;
			continue;
		}
		qos::runtime::print("== {} ({} bytes)\n", table.signature_view(), table.length);
		if (hex_dump) {
			lsacpi::detail::print_hex_dump(table);
		} else {
			lsacpi::detail::print_text_runs(table);
		}
	}
	return all_found ? 0 : 1;
}
