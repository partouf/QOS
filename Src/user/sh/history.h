// The commands the shell ran, for Up and Down
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace sh {

constexpr std::size_t HISTORY_SIZE = 64;

// The commands run, oldest first, at most HISTORY_SIZE
class History {
public:
	// A command run: kept, unless it is the newest already
	void add(const std::string &command);
	std::size_t size() const;
	const std::string &operator[](std::size_t index) const;

private:
	std::vector<std::string> entries_;
};

} // namespace sh
