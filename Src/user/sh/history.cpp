#include "history.h"

namespace sh {

void History::add(const std::string &command)
{
	if (!entries_.empty() && entries_.back() == command) {
		return;
	}
	if (entries_.size() == HISTORY_SIZE) {
		entries_.erase(entries_.begin());
	}
	entries_.push_back(command);
}

std::size_t History::size() const
{
	return entries_.size();
}

const std::string &History::operator[](const std::size_t index) const
{
	return entries_[index];
}

} // namespace sh
