// frametest [MEGABYTES] [COPIES]: whether every page a program gets is its
// own, whatever memory is behind it (Docs/HighMemory.md): copies of the
// program (fork) each take that much memory and write into every page whose
// it is; once all have, each looks whether that is still there. If a frame's
// number were cut somewhere, two pages would share one. The memory is taken
// twice, with the first half given back in between, and must be free again at
// the end. Exits with 42 if all is well, else with how many things weren't.
#include "qos/modules/memory.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <vector>

#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

namespace frametest::detail {

constexpr std::uint32_t PAGE = 4096;
constexpr std::uint32_t PIECE = 16 * 1024 * 1024;

int failed = 0;

void check(const bool ok, const char *what)
{
	std::printf("frametest: %s %s\n", what, ok ? "ok" : "FAILED");
	failed += ok ? 0 : 1;
}

void rest()
{
	const timespec time{.tv_sec = 0, .tv_nsec = 5000000};
	nanosleep(&time, nullptr);
}

// A page's mark: at its start, its middle and its end
struct Mark {
	std::uint32_t owner;
	std::uintptr_t address;
	std::uint32_t round;

	friend bool operator==(const Mark &, const Mark &) = default;
};
constexpr std::uint32_t PLACES[] = {0, PAGE / 2, PAGE - sizeof(Mark)};

void write_marks(char *const piece, const std::uint32_t round)
{
	for (std::uint32_t at = 0; at < PIECE; at += PAGE) {
		const Mark mark{static_cast<std::uint32_t>(getpid()), reinterpret_cast<std::uintptr_t>(piece + at), round};
		for (const auto place : PLACES) {
			*reinterpret_cast<volatile std::uint32_t *>(piece + at + place) = mark.owner;
			*reinterpret_cast<Mark *>(piece + at + place) = mark;
		}
	}
	rest();	// the others on this core
}

std::uint32_t wrong_marks(const char *const piece, const std::uint32_t round)
{
	std::uint32_t wrong = 0;
	for (std::uint32_t at = 0; at < PIECE; at += PAGE) {
		const Mark mark{static_cast<std::uint32_t>(getpid()), reinterpret_cast<std::uintptr_t>(piece + at), round};
		for (const auto place : PLACES) {
			wrong += *reinterpret_cast<const Mark *>(piece + at + place) == mark ? 0 : 1;
		}
	}
	rest();
	return wrong;
}

// New pages are zeros, also those another program had before
bool is_zero(const char *const piece)
{
	for (std::uint32_t at = 0; at < PIECE; at += PAGE) {
		for (const auto place : PLACES) {
			if (*reinterpret_cast<const std::uint32_t *>(piece + at + place) != 0) {
				return false;
			}
		}
	}
	return true;
}

// A copy that ends at once: the memory of a program that ended is freed with
// the next start
void free_the_last()
{
	if (const auto last = fork(); last == 0) {
		_exit(0);
	} else {
		waitpid(last, nullptr, 0);
	}
}

// One copy's work; 0 or what went wrong
int run(const std::uint32_t pieces, const std::uint32_t start)
{
	std::vector<char *> memory;
	const auto take = [&memory](const std::uint32_t round) {
		auto *const piece = static_cast<char *>(mmap(nullptr, PIECE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
		if (piece == MAP_FAILED) {
			return 1;
		}
		memory.push_back(piece);
		const bool was_zero = is_zero(piece);
		write_marks(piece, round);
		return was_zero ? 0 : 2;
	};
	for (std::uint32_t i = 0; i < pieces; ++i) {
		if (const int wrong = take(1); wrong != 0) {
			return wrong;
		}
	}
	while (std::time(nullptr) < static_cast<std::time_t>(start)) {
		rest();	// for the others to have written too
	}
	for (const auto *piece : memory) {
		if (wrong_marks(piece, 1) != 0) {
			return 3;
		}
	}
	const auto half = memory.size() / 2;
	for (std::size_t i = 0; i < half; ++i) {
		munmap(memory[i], PIECE);
	}
	memory.erase(memory.begin(), memory.begin() + static_cast<std::ptrdiff_t>(half));
	for (std::size_t i = 0; i < half; ++i) {
		if (const int wrong = take(2); wrong != 0) {
			return 10 + wrong;
		}
	}
	for (std::size_t i = 0; i < memory.size(); ++i) {
		if (wrong_marks(memory[i], i + half < memory.size() ? 1 : 2) != 0) {
			return 14;
		}
	}
	return 0;
}

} // namespace frametest::detail

int main(const int argc, char **const argv)
{
	using namespace frametest::detail;
	const std::uint32_t megabytes = argc > 1 ? std::atoi(argv[1]) : 64;
	const std::uint32_t copies = argc > 2 ? std::atoi(argv[2]) : 3;
	const std::uint32_t seconds = argc > 3 ? std::atoi(argv[3]) : 2;	// until all have written
	constexpr std::uint32_t FRAMES_PER_MEGABYTE = 256;
	free_the_last();	// twice: what this takes the first time isn't counted
	free_the_last();
	const auto before = memory::free_frames();
	const auto low_before = memory::free_low_frames();
	std::printf("frametest: %lu MB free, %lu of it low; %lu copies of %lu MB\n", static_cast<unsigned long>(before / FRAMES_PER_MEGABYTE),
		static_cast<unsigned long>(low_before / FRAMES_PER_MEGABYTE), static_cast<unsigned long>(copies),
		static_cast<unsigned long>(megabytes));
	const auto start = static_cast<std::uint32_t>(std::time(nullptr)) + seconds;
	std::vector<pid_t> children;
	for (std::uint32_t i = 0; i < copies; ++i) {
		const auto child = fork();
		if (child == 0) {
			_exit(run(megabytes / (PIECE / 1024 / 1024), start));
		}
		check(child > 0, "a copy started");
		children.push_back(child);
	}
	while (std::time(nullptr) < static_cast<std::time_t>(start)) {
		rest();
	}
	std::printf("frametest: all have theirs: %lu MB free, %lu of it low\n",
		static_cast<unsigned long>(memory::free_frames() / FRAMES_PER_MEGABYTE),
		static_cast<unsigned long>(memory::free_low_frames() / FRAMES_PER_MEGABYTE));
	for (const auto child : children) {
		int status = 0;
		const bool has_ended = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status);
		if (has_ended && WEXITSTATUS(status) != 0) {
			std::printf("frametest: what went wrong: %d (1, 11: no memory; 2, 12: not zeros; 3, 14: not its own)\n", WEXITSTATUS(status));
		}
		check(has_ended && WEXITSTATUS(status) == 0, "every page was its own");
	}
	free_the_last();
	const auto after = memory::free_frames();
	const auto low_after = memory::free_low_frames();
	std::printf("frametest: %ld pages fewer than before, %ld of them low\n", static_cast<long>(before - after),
		static_cast<long>(low_before - low_after));
	constexpr std::uint32_t SOME = 1000;	// other programs run too
	check(after + SOME > before, "the memory is free again");
	check(low_after + SOME > low_before, "the low one too");
	std::printf("frametest: %d failed\n", failed);
	return failed == 0 ? 42 : failed;
}
