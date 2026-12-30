#pragma once
// sshd --sftp: the SFTP server (scp, sftp) as the user it is started as, on
// its standard streams, with libssh's: that answers on an SSH channel, so
// its writing goes through here (the linker's --wrap, CMakeLists.txt)

namespace sshd::sftp_server {

// Until the input ends: the exit code
int run();

} // namespace sshd::sftp_server
