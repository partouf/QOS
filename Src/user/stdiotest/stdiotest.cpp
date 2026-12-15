// stdiotest: tests the C <stdio.h> of programs (picolibc on libposix's
// files and standard streams, Src/user/compat/posix): opening
// in every mode, reading and writing across the buffer (BUFSIZ), seeking,
// ungetc, wide characters, errors and errno, rename, remove, the limit of open files, and the
// standard streams. Prints every check that fails and a summary; exits with the
// number of failures. Changes the disk (etc/stdio.txt and friends, removed
// again at the end). "stdiotest unclosed" only writes etc/unclosed.txt
// without closing it, for checking that the exit flushes it.
#include <cerrno>
#include <clocale>
#include <cstdio>
#include <cstring>
#include <cwchar>

#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <cstdint>
#include <string_view>

using namespace std::literals;

namespace stdiotest::detail {

constexpr const char *PATH = "etc/stdio.txt";
constexpr std::uint32_t BIG = 3000;	// several buffers (BUFSIZ 512)

std::uint32_t checks;
std::uint32_t failures;
char data[BIG];
char back[BIG + 16];

void check(const std::string_view what, const bool ok)
{
	++checks;
	if (!ok) {
		++failures;
		qos::runtime::println(qos::runtime::stream::err(), "stdiotest FAIL: {}", what);
	}
}

char pattern_byte(const std::uint32_t at)
{
	return static_cast<char>('a' + (at * 7 + at / 26) % 26);
}

long size_of(const char *path)
{
	std::FILE *file = std::fopen(path, "r");
	if (file == nullptr) {
		return -1;
	}
	const long size = std::fseek(file, 0, SEEK_END) == 0 ? std::ftell(file) : -1;
	std::fclose(file);
	return size;
}

void test_writing_and_reading()
{
	for (std::uint32_t i = 0; i < BIG; ++i) {
		data[i] = pattern_byte(i);
	}
	std::FILE *file = std::fopen(PATH, "w");
	check("fopen w makes the file", file != nullptr);
	if (file == nullptr) {
		return;
	}
	check("fputs", std::fputs("first line\n", file) >= 0);
	check("fputc", std::fputc('x', file) == 'x' && std::fputc('\n', file) == '\n');
	check("fwrite in one piece", std::fwrite(data, 1, BIG, file) == BIG);
	check("fwrite in pieces of 7", [file] {
		for (std::uint32_t at = 0; at < 700; at += 7) {
			if (std::fwrite(data + at, 1, 7, file) != 7) {
				return false;
			}
		}
		return true;
	}());
	check("ftell after writing", std::ftell(file) == 11 + 2 + BIG + 700);
	check("fclose", std::fclose(file) == 0);
	check("the size on disk", size_of(PATH) == 11 + 2 + BIG + 700);

	file = std::fopen(PATH, "r");
	check("fopen r", file != nullptr);
	if (file == nullptr) {
		return;
	}
	char line[64];
	check("fgets the first line", std::fgets(line, sizeof(line), file) != nullptr && std::string_view{line} == "first line\n"sv);
	check("fgetc", std::fgetc(file) == 'x' && std::getc(file) == '\n');
	check("fread across the buffer", std::fread(back, 1, BIG, file) == BIG && std::memcmp(back, data, BIG) == 0);
	bool small_ok = true;
	for (std::uint32_t at = 0; at < 700 && small_ok; ++at) {
		small_ok = std::fgetc(file) == static_cast<unsigned char>(data[at]);
	}
	check("fgetc 700 times (buffer refills)", small_ok);
	check("EOF at the end", std::fgetc(file) == EOF && std::feof(file) != 0 && std::ferror(file) == 0);
	check("fread at the end", std::fread(back, 1, 10, file) == 0);
	check("writing a file opened for reading fails", std::fputc('y', file) == EOF);
	std::clearerr(file);
	check("clearerr", std::feof(file) == 0 && std::ferror(file) == 0);

	check("fseek SEEK_SET", std::fseek(file, 6, SEEK_SET) == 0 && std::fgetc(file) == 'l');
	check("fseek SEEK_CUR", std::fseek(file, 3, SEEK_CUR) == 0 && std::fgetc(file) == '\n');
	check("fseek SEEK_END", std::fseek(file, -1, SEEK_END) == 0 && std::fgetc(file) == static_cast<unsigned char>(data[699]));
	check("fseek before the start", std::fseek(file, -1, SEEK_SET) != 0 && errno == EINVAL);
	std::rewind(file);
	check("rewind", std::fgetc(file) == 'f' && std::ftell(file) == 1);
	check("ungetc", std::ungetc('Q', file) == 'Q' && std::ftell(file) == 0 && std::fgetc(file) == 'Q'
		&& std::fgetc(file) == 'i');
	std::fpos_t position;
	check("fgetpos / fsetpos", std::fgetpos(file, &position) == 0 && std::fgetc(file) == 'r'
		&& std::fsetpos(file, &position) == 0 && std::fgetc(file) == 'r');
	std::fclose(file);
}

void test_modes()
{
	// a: at the end, whatever the position
	std::FILE *file = std::fopen(PATH, "a");
	check("fopen a", file != nullptr && std::fputs("tail\n", file) >= 0 && std::fclose(file) == 0);
	check("a appended", size_of(PATH) == 11 + 2 + BIG + 700 + 5);

	// r+: read and write in place
	file = std::fopen(PATH, "r+");
	check("fopen r+", file != nullptr);
	if (file != nullptr) {
		check("r+ write over", std::fseek(file, 0, SEEK_SET) == 0 && std::fputs("FIRST", file) >= 0);
		check("r+ read after writing", std::fseek(file, 0, SEEK_SET) == 0 && std::fgets(back, 12, file) != nullptr
			&& std::string_view{back} == "FIRST line\n"sv);
		std::fclose(file);
	}
	check("r+ kept the size", size_of(PATH) == 11 + 2 + BIG + 700 + 5);

	// w on a file that exists: empty again
	file = std::fopen(PATH, "w");
	check("w empties", file != nullptr && std::fclose(file) == 0 && size_of(PATH) == 0);

	// w+: write, then read back
	file = std::fopen(PATH, "w+");
	check("fopen w+", file != nullptr);
	if (file != nullptr) {
		check("w+ write then read", std::fputs("both ways\n", file) >= 0 && std::fseek(file, 0, SEEK_SET) == 0
			&& std::fgets(back, 20, file) != nullptr && std::string_view{back} == "both ways\n"sv);
		std::fclose(file);
	}

	// a+: read from anywhere (it starts at the end: implementation-defined), write at the end
	file = std::fopen(PATH, "a+");
	check("fopen a+", file != nullptr);
	if (file != nullptr) {
		check("a+ reads from the start", std::fseek(file, 0, SEEK_SET) == 0 && std::fgetc(file) == 'b');
		check("a+ writes at the end", std::fputs("more\n", file) >= 0 && std::fflush(file) == 0
			&& std::fseek(file, 0, SEEK_SET) == 0 && std::fread(back, 1, 15, file) == 15
			&& std::memcmp(back, "both ways\nmore\n", 15) == 0);
		std::fclose(file);
	}
}

void test_errors()
{
	errno = 0;
	check("r of a missing file", std::fopen("etc/none.txt", "r") == nullptr && errno == ENOENT);
	// No "wx" (C11): picolibc 1.8.12 ignores the x
	check("a bad mode", std::fopen(PATH, "q") == nullptr && errno == EINVAL);
	check("a directory", std::fopen("etc", "r") == nullptr && errno == EISDIR);
	check("a leading slash is ignored", [] {
		std::FILE *file = std::fopen("/etc/stdio.txt", "r");
		return file != nullptr && std::fclose(file) == 0;
	}());

	// FOPEN_MAX files at once, then one more is refused
	std::FILE *open[FOPEN_MAX];
	std::uint32_t opened = 0;
	while (opened < FOPEN_MAX && (open[opened] = std::fopen(PATH, "r")) != nullptr) {
		++opened;
	}
	check("FOPEN_MAX files open", opened == FOPEN_MAX);
	check("one more: EMFILE", std::fopen(PATH, "r") == nullptr && errno == EMFILE);
	for (std::uint32_t i = 0; i < opened; ++i) {
		std::fclose(open[i]);
	}
	check("a slot is free again", [] {
		std::FILE *file = std::fopen(PATH, "r");
		return file != nullptr && std::fclose(file) == 0;
	}());

	const long size = size_of(PATH);
	check("rename and back", size > 0 && std::rename(PATH, "etc/renamed.txt") == 0 && size_of(PATH) == -1
		&& size_of("etc/renamed.txt") == size && std::rename("etc/renamed.txt", PATH) == 0 && size_of(PATH) == size);
	errno = 0;
	check("rename a missing file", std::rename("etc/none.txt", "etc/x.txt") == -1 && errno == ENOENT);
	check("remove", std::remove(PATH) == 0 && std::fopen(PATH, "r") == nullptr);
	check("remove again", std::remove(PATH) != 0 && errno == ENOENT);
	errno = ENOENT;
	std::perror("stdiotest (perror, expected)");
}

// Wide characters: multibyte in a file (UTF-8 once setlocale chose it),
// as they are in a string
void test_wide_characters()
{
	wchar_t wide[32];
	check("swprintf", std::swprintf(wide, 32, L"%ls %d", L"caf\u00e9", 42) == 7 && std::wcscmp(wide, L"caf\u00e9 42") == 0);
	int number = 0;
	check("swscanf", std::swscanf(L"12 \u20ac", L"%d %ls", &number, wide) == 2 && number == 12 && std::wcscmp(wide, L"\u20ac") == 0);

	std::FILE *file = std::fopen(PATH, "w");
	check("the C locale refuses what isn't ASCII", (errno = 0, std::fputwc(L'\u00e9', file)) == WEOF && errno == EILSEQ
		&& std::ferror(file) != 0);
	std::fclose(file);

	check("setlocale(LC_ALL, \"\")", std::setlocale(LC_ALL, "") == "C.UTF-8"sv);
	constexpr std::string_view UTF_8 = "abc \xc3\xa9 \xe2\x82\xac \xf0\x9f\x98\x80 7\nx"sv;
	file = std::fopen(PATH, "w");
	check("fwprintf, fputws, fputwc", std::fwprintf(file, L"abc %lc %s ", L'\u00e9', "\xe2\x82\xac") == 8
		&& std::fputws(L"\U0001F600 7\n", file) >= 0 && std::fputwc(L'x', file) == L'x' && std::fclose(file) == 0);
	file = std::fopen(PATH, "r");
	const auto size = std::fread(back, 1, sizeof(back), file);
	check("they are UTF-8 in the file", std::string_view{back, size} == UTF_8);
	std::rewind(file);
	check("fgetws", std::fgetws(wide, 32, file) == wide && std::wcscmp(wide, L"abc \u00e9 \u20ac \U0001F600 7\n") == 0);
	check("ungetwc", std::fgetwc(file) == L'x' && std::ungetwc(L'\u20ac', file) == L'\u20ac' && std::fgetwc(file) == L'\u20ac');
	check("fgetwc at the end", std::fgetwc(file) == WEOF && std::feof(file) != 0 && std::ferror(file) == 0);
	std::fclose(file);

	file = std::fopen(PATH, "w");
	std::fputs("a\xff", file);
	std::fclose(file);
	file = std::fopen(PATH, "r");
	check("fgetwc of invalid UTF-8", std::fgetwc(file) == L'a' && (errno = 0, std::fgetwc(file)) == WEOF && errno == EILSEQ
		&& std::ferror(file) != 0);
	std::fclose(file);
	std::remove(PATH);
	std::setlocale(LC_ALL, "C");
}

void test_standard_streams()
{
	check("puts", std::puts("stdiotest: puts to stdout") >= 0);
	check("fputs to stdout, putchar", std::fputs("stdiotest: fputs to stdout", stdout) >= 0 && std::putchar('\n') == '\n');
	qos::runtime::println("stdiotest: qos::runtime::println in between");
	check("fputs to stderr", std::fputs("stdiotest: fputs to stderr\n", stderr) >= 0);
	check("stdin is empty (not redirected)", std::getchar() == EOF && std::feof(stdin) != 0);
	check("no seeking on stdout", std::fseek(stdout, 0, SEEK_SET) != 0 && errno == ESPIPE && std::ftell(stdout) == -1);
	check("fflush(nullptr)", std::fflush(nullptr) == 0);
}

} // namespace stdiotest::detail

int main()
{
	// "unclosed": a line into etc/unclosed.txt, never closed: the exit must
	// flush it (checked from outside: qosfs cat, mtype)
	const auto arguments = qos::runtime::arguments();
	if (arguments.size() == 1 && arguments[0] == "unclosed"sv) {
		std::FILE *file = std::fopen("etc/unclosed.txt", "w");
		return file != nullptr && std::fputs("written without fclose\n", file) >= 0 ? 0 : 1;
	}
	stdiotest::detail::test_writing_and_reading();
	stdiotest::detail::test_modes();
	stdiotest::detail::test_errors();
	stdiotest::detail::test_wide_characters();
	stdiotest::detail::test_standard_streams();
	qos::runtime::println("stdiotest: {} checks, {} failed", stdiotest::detail::checks, stdiotest::detail::failures);
	return static_cast<int>(stdiotest::detail::failures);
}
