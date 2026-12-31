// Sockets as the standard streams of a QOS program that exec runs: node
// gives the programs it starts sockets, where a shell gives pipes. RUN only
// takes a path, which a socket hasn't: the program gets a pipe instead, and
// bin/linux, which waits for the program anyway (execution.cpp), carries
// what goes through it (socket_streams.cpp)
#pragma once

#include "../compat/posix/files/pipe_ends.h"

#include <array>
#include <cstddef>
#include <vector>

namespace linux_layer::socket_streams {

struct Carried {
	int from;
	int to;
	bool is_input;	// to the program
	std::vector<char> data;	// read, from start on not written yet
	std::size_t start;
	std::size_t end;
};

class Carrier {
public:
	Carrier() = default;
	Carrier(const Carrier &) = delete;
	Carrier &operator=(const Carrier &) = delete;
	~Carrier();

	// A pipe for standard stream descriptor (0 to 2), a socket; the
	// program's end goes into handed (pipe_ends.h)
	qos::posix::pipe_ends::Placed place(int descriptor, std::vector<qos::posix::descriptors::OpenFile> &handed);

	// After the start (and hand_back): the program's ends closed here, so
	// that its end is seen
	void close_given();

	// Carry what is there, waiting up to timeout_ms for it. is_running:
	// whether the program still is; input ends with it. False once no
	// output can come any more.
	bool carry(bool is_running, int timeout_ms);

private:
	std::vector<Carried> carried_;
	std::vector<int> given_;
	std::array<int, 3> pipe_of_{-1, -1, -1};	// the program's end, per standard stream
};

} // namespace linux_layer::socket_streams
