// The text mode (see text_mode.h)
#include "text_mode.h"

#include "qos/modules/fs.h"

#include <algorithm>
#include <cstddef>

namespace g19d::text {

bool TextMode::start()
{
	add_line("g19d: lines sent to the local socket");
	add_line("\"g19d\" show here (jot -d LINE...).");
	return fs::listen(NAME, listener_) == 0;
}

void TextMode::add_line(std::string line)
{
	std::ranges::replace(line, '\t', ' ');
	history_.push_back(std::move(line));
	is_changed_ = true;
	back_ = 0;	// the newest shown again
	if (history_.size() > HISTORY) {
		history_.pop_front();
	}
}

bool TextMode::take_from(Client &client)
{
	std::byte buffer[1024];
	for (;;) {
		const auto count = fs::receive(client.stream, buffer);
		if (count == fs::NOT_YET) {
			return true;
		}
		if (count == 0 || count == fs::NO_SIZE) {
			if (!client.partial.empty()) {
				add_line(std::move(client.partial));
			}
			fs::close_socket(client.stream);
			return false;
		}
		for (std::uint32_t i = 0; i < count; ++i) {
			const auto character = static_cast<char>(buffer[i]);
			if (character == '\n') {
				add_line(std::move(client.partial));
				client.partial.clear();
			} else if (character != '\r') {
				client.partial.push_back(character);
			}
		}
	}
}

bool TextMode::take_messages()
{
	fs::Accepted accepted;
	while (fs::accept(listener_, accepted) == 0) {
		clients_.push_back({accepted.stream, {}});
	}
	std::erase_if(clients_, [this](Client &client) { return !take_from(client); });
	const bool is_changed = is_changed_;
	is_changed_ = false;
	return is_changed;
}

void TextMode::scroll(const std::int32_t rows)
{
	back_ = static_cast<std::uint32_t>(std::max<std::int64_t>(0, std::int64_t{back_} + rows));
}

std::vector<panel::Line> TextMode::lines(const std::uint32_t columns, const std::uint32_t rows) const
{
	std::vector<panel::Line> all;
	for (const auto &line : history_) {
		for (std::size_t at = 0; at == 0 || at < line.size(); at += columns) {
			all.push_back({line.substr(at, columns), false});
		}
	}
	const std::size_t most_back = all.size() > rows ? all.size() - rows : 0;
	const std::size_t back = std::min<std::size_t>(back_, most_back);
	const std::size_t end = all.size() - back;
	const std::size_t start = end > rows ? end - rows : 0;
	return {all.begin() + static_cast<std::ptrdiff_t>(start), all.begin() + static_cast<std::ptrdiff_t>(end)};
}

} // namespace g19d::text
