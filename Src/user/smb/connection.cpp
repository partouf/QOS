#include "connection.h"

namespace smb {

namespace connection::detail {

constexpr int TIMEOUT_SECONDS = 20;	// without an answer

} // namespace connection::detail

Connection::Connection() : context_{smb2_init_context()}
{
}

Connection::~Connection()
{
	if (context_ == nullptr) {
		return;
	}
	if (is_open_) {
		smb2_disconnect_share(context_);
	}
	smb2_destroy_context(context_);
}

bool Connection::open(const std::string &server, const std::string_view share, const Credentials &credentials,
	const bool is_encrypted)
{
	if (context_ == nullptr) {
		return false;
	}
	smb2_set_timeout(context_, connection::detail::TIMEOUT_SECONDS);
	smb2_set_authentication(context_, SMB2_SEC_NTLMSSP);
	// Every message signed, so nobody on the way changes one unseen; a
	// guest has no key to sign with
	smb2_set_security_mode(context_, SMB2_NEGOTIATE_SIGNING_ENABLED);
	smb2_set_sign(context_, credentials.user.empty() ? 0 : 1);
	smb2_set_seal(context_, is_encrypted ? 1 : 0);
	smb2_set_user(context_, credentials.user.c_str());
	if (!credentials.password.empty()) {
		smb2_set_password(context_, credentials.password.c_str());
	}
	if (!credentials.domain.empty()) {
		smb2_set_domain(context_, credentials.domain.c_str());
	}
	is_open_ = smb2_connect_share(context_, server.c_str(), std::string{share}.c_str(), credentials.user.c_str()) == 0;
	return is_open_;
}

std::string Connection::error() const
{
	std::string text{context_ != nullptr ? smb2_get_error(context_) : "no memory"};
	while (text.ends_with('\n')) {
		text.pop_back();
	}
	return text.empty() ? "failed" : text;
}

} // namespace smb
