// SFTP requests on an open file's handle that libssh's SFTP server doesn't
// serve (FSETSTAT: scp -p, OpenSSH's sftp when it keeps a file's mode),
// carried out as the same request on the file's path (SETSTAT), which it
// does serve (chmod, utimes, ... through libposix)
#pragma once

#include <libssh/libssh.h>
#include <libssh/sftp.h>

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace sshd::sftp_handles {

// The files a client opened, by libssh's record of each handle (what
// sftp_handle gives), with the paths it opened them as
class OpenedFiles {
public:
	// Hand one whole SFTP packet to libssh's server
	// (sftp_channel_default_data_callback, with sftp as its userdata): an
	// FSETSTAT on a file opened here as a SETSTAT of its path; OPEN and
	// CLOSE are noted. What that callback returns.
	int serve(ssh_session session, ssh_channel channel, std::span<std::uint8_t> packet, sftp_session &sftp);

private:
	struct OpenedFile {
		const void *record;	// libssh's, for the handle
		std::string path;
	};

	std::vector<OpenedFile> files_;
};

} // namespace sshd::sftp_handles
