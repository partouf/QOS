#pragma once

// The text mode (namespace g19d::text): lines that other programs send to
// the local socket NAME ("g19d"), kept (the last HISTORY), shown newest at
// the bottom; up and down scroll back and forth.

#include "panel.h"

#include "qos/modules/sockets.h"

#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <vector>

namespace g19d::text {

constexpr std::string_view NAME = "g19d";
constexpr std::size_t HISTORY = 500;

class TextMode {
public:
	// Listening on NAME; false if another has it
	bool start();
	// New clients taken, what they sent read; whether lines came
	bool take_messages();
	void add_line(std::string line);
	// rows further back (negative: forward)
	void scroll(std::int32_t rows);
	std::vector<panel::Line> lines(std::uint32_t columns, std::uint32_t rows) const;

private:
	struct Client {
		sockets::Stream stream;
		std::string partial;	// a line not ended yet
	};
	bool take_from(Client &client);	// false once it has closed

	sockets::Listener listener_ = sockets::Listener::NONE;
	std::vector<Client> clients_;
	std::deque<std::string> history_;
	std::uint32_t back_ = 0;	// rows scrolled back
	bool is_changed_ = false;	// lines added since take_messages
};

} // namespace g19d::text
