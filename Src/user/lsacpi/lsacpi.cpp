// lsacpi: the firmware's ACPI tables (QKernel's module acpi). Without
// arguments one line per table: number, signature, physical address,
// length, revision, OEM IDs and whether the checksum is right. With
// signatures, those tables: "lsacpi DSDT" prints the text in it (every run
// of 4 or more printable characters, which for the DSDT shows its device
// and method names), "lsacpi -x HPET" a hex dump. Exits with 0, or 1 if a
// table named doesn't exist.
#include "qos/modules/acpi.h"
#include "qos/user/print.h"
#include "qos/user/stream.h"
#include "qos/user/user.h"

#include <cstdint>
#include <span>
#include <string_view>

using namespace std::literals;

namespace lsacpi::detail {

constexpr std::uint32_t HEADER = 36;	// skipped by the text: the list shows it
constexpr std::uint32_t MIN_RUN = 4;
constexpr std::uint32_t WIDTH = 78;

void list()
{
	qos::user::println("  # SIG  ADDRESS     LENGTH REV  OEM    TABLE     CREATOR  CHECKSUM");
	acpi::Table table;
	for (std::uint32_t index = 0; acpi::table(index, table); ++index) {
		const bool header = (table.flags & acpi::HAS_HEADER) != 0;
		qos::user::print("{:>3} {} 0x{:08X} {:>6} {:>3}  {} {}  {}     {}\n", index, table.signature_view(), table.address,
			table.length, header ? table.revision : 0, table.oem_view(), table.oem_table_view(),
			table.creator_view(),
			!header ? "-"sv : (table.flags & acpi::CHECKSUM_OK) != 0 ? "ok"sv : "WRONG"sv);
	}
}

// Every run of MIN_RUN or more printable characters, separated by spaces,
// lines up to WIDTH
void text(const acpi::Table &table)
{
	auto &out = qos::user::stream::out();
	char run[WIDTH];
	std::uint32_t run_length = 0;
	std::uint32_t column = 0;
	bool long_run = false;	// the run already started on the line (longer than WIDTH)
	const auto end_run = [&] {
		if (run_length >= MIN_RUN || long_run) {
			if (!long_run && column + run_length + 1 > WIDTH) {
				out.write("\n"sv);
				column = 0;
			}
			out.write(std::string_view{run, run_length});
			out.write(" "sv);
			column += run_length + 1;
		}
		run_length = 0;
		long_run = false;
	};
	char chunk[256];
	const std::uint32_t start = (table.flags & acpi::HAS_HEADER) != 0 ? HEADER : 8;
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
				long_run = true;
			}
			run[run_length++] = static_cast<char>(c);
		}
		offset += count;
	}
	end_run();
	out.write("\n"sv);
}

// 16 bytes per line: offset, hex, the printable characters
void hex(const acpi::Table &table)
{
	char line[16];
	for (std::uint32_t offset = 0;; offset += sizeof(line)) {
		const auto count = acpi::read(table.index, offset, std::span<char>{line, sizeof(line)});
		if (count == 0 || count == acpi::NONE) {
			break;
		}
		qos::user::print("{:04X} ", offset);
		for (std::uint32_t i = 0; i < sizeof(line); ++i) {
			if (i < count) {
				qos::user::print(" {:02X}", static_cast<unsigned char>(line[i]));
			} else {
				qos::user::print("   ");
			}
		}
		char shown[sizeof(line)];
		for (std::uint32_t i = 0; i < count; ++i) {
			const auto c = static_cast<unsigned char>(line[i]);
			shown[i] = c >= 0x20 && c < 0x7F ? static_cast<char>(c) : '.';
		}
		qos::user::print("  {}\n", std::string_view{shown, count});
	}
}

} // namespace lsacpi::detail

int main()
{
	const auto arguments = qos::user::arguments();
	if (arguments.empty()) {
		lsacpi::detail::list();
		return 0;
	}
	bool hex = false;
	bool all_found = true;
	for (const std::string_view argument : arguments) {
		if (argument == "-x"sv) {
			hex = true;
			continue;
		}
		const auto index = acpi::find(argument);
		acpi::Table table;
		if (index == acpi::NONE || !acpi::table(index, table)) {
			qos::user::print(qos::user::stream::err(), "lsacpi: no table {}\n", argument);
			all_found = false;
			continue;
		}
		qos::user::print("== {} ({} bytes)\n", table.signature_view(), table.length);
		if (hex) {
			lsacpi::detail::hex(table);
		} else {
			lsacpi::detail::text(table);
		}
	}
	return all_found ? 0 : 1;
}
