// Pipes' ends and named pipes for a started program (see pipe_ends.h)
#include "files/pipe_ends.h"
#include "files/fifos.h"
#include "files/pipes.h"

#include "qos/modules/channels.h"
#include "qos/modules/fs.h"

#include <errno.h>
#include <unistd.h>

namespace qos::posix::pipe_ends {

std::optional<Placed> place(const int fd, const descriptors::OpenFile file, std::vector<descriptors::OpenFile> &handed)
{
	const bool is_input = fd == STDIN_FILENO;
	const auto *operations = descriptors::operations_of(file);
	if (operations == &fifos::OPERATIONS) {
		const auto path = fifos::path_holding(file, is_input ? fs::StreamEnd::READER : fs::StreamEnd::WRITER);
		return path ? Placed{0, std::string{*path}} : Placed{ENOTSUP, {}};
	}
	if (operations != &pipes::READ_END_OPERATIONS && operations != &pipes::WRITE_END_OPERATIONS) {
		return std::nullopt;
	}
	if (operations != (is_input ? &pipes::READ_END_OPERATIONS : &pipes::WRITE_END_OPERATIONS)) {
		return Placed{ENOTSUP, {}};
	}
	if (is_input && pipes::is_finished(file)) {
		return Placed{0, std::string{channels::NULL_DEVICE}};	// make's input for all jobs but one
	}
	auto path = pipes::share(file);
	if (path.empty()) {
		return Placed{EAGAIN, {}};
	}
	handed.push_back(file);
	return Placed{0, std::move(path)};
}

void hand_back(const std::vector<descriptors::OpenFile> &handed, const bool started)
{
	for (const auto file : handed) {
		pipes::shared(file, started);
	}
}

} // namespace qos::posix::pipe_ends
