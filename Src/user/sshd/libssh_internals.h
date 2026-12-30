#pragma once
// Functions of libssh (its include/libssh/pki.h, 0.12.2) that its installed
// headers leave out: sbin/sshd hands on the signature of a login, and
// sbin/sudod checks it itself. libssh is linked statically: they are there.
#include <libssh/libssh.h>

#include <stddef.h>

extern "C" {
typedef struct ssh_signature_struct *ssh_signature;
void ssh_signature_free(ssh_signature signature);
int ssh_pki_export_signature_blob(const ssh_signature signature, ssh_string *blob);
int ssh_pki_import_signature_blob(const ssh_string blob, const ssh_key public_key, ssh_signature *signature);
int ssh_pki_signature_verify(ssh_session session, ssh_signature signature, const ssh_key key, const unsigned char *text, size_t size);
int ssh_pki_import_pubkey_blob(const ssh_string blob, ssh_key *key);
}
