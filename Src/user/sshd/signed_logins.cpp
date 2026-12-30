#include "signed_logins.h"
#include "libssh_internals.h"

#include <cstddef>
#include <utility>

namespace sshd::signed_logins::detail {

// All clients' threads are on one core, and none rests between the check and
// the callback
ssh_session checked_session = nullptr;
Signed checked;

} // namespace sshd::signed_logins::detail

extern "C" int __real_ssh_pki_signature_verify(ssh_session session, ssh_signature signature, const ssh_key key,
	const unsigned char *text, size_t size);

extern "C" int __wrap_ssh_pki_signature_verify(ssh_session session, ssh_signature signature, const ssh_key key,
	const unsigned char *text, size_t size)
{
	namespace detail = sshd::signed_logins::detail;
	detail::checked_session = nullptr;
	const int result = __real_ssh_pki_signature_verify(session, signature, key, text, size);
	ssh_string blob = nullptr;
	if (result == SSH_OK && ssh_pki_export_signature_blob(signature, &blob) == SSH_OK) {
		detail::checked = {std::string{reinterpret_cast<const char *>(text), size},
			std::string{static_cast<const char *>(ssh_string_data(blob)), ssh_string_len(blob)}};
		detail::checked_session = session;
	}
	ssh_string_free(blob);
	return result;
}

namespace sshd::signed_logins {

std::optional<Signed> take(const ssh_session session)
{
	if (std::exchange(detail::checked_session, nullptr) != session) {
		return std::nullopt;
	}
	return std::exchange(detail::checked, {});
}

} // namespace sshd::signed_logins
