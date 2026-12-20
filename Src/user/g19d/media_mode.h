#pragma once

// The media mode (namespace g19d::media): the folders and films under a
// top folder, one folder at a time, a title row and an entry chosen; up
// and down choose, OK or right enters a folder or plays a film, back or
// left goes up a folder.

#include "panel.h"

#include "qos/modules/g19.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace g19d::media {

class MediaMode {
public:
	explicit MediaMode(std::string top);

	// A key: the path of a film to play (from the root, "/data/..."), if it
	// chose one
	std::optional<std::string> press(g19::Key key);
	std::vector<panel::Line> lines(std::uint32_t columns, std::uint32_t rows) const;
	void list();	// the folder again

private:
	struct Entry {
		std::string name;
		bool is_folder;
	};
	std::string path_of(const Entry &entry) const;
	void enter(std::string folder);

	std::string top_;
	std::string folder_;	// top_ or below it
	std::vector<Entry> entries_;
	std::size_t chosen_ = 0;
};

} // namespace g19d::media
