// Starting programs, one thread at a time: each gets an environment offered
// to "the next program started" (userenv::offer)
#pragma once

namespace sshd::starting {

class Hold {
public:
	Hold();
	~Hold();
	Hold(const Hold &) = delete;
	Hold &operator=(const Hold &) = delete;
};

} // namespace sshd::starting
