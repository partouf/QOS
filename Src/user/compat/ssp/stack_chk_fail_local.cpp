// libssp_nonshared.a: what a shared library (lib/*.so) built with the stack
// protector needs inside itself. On i386, position-independent code calls
// __stack_chk_fail_local, a hidden symbol every shared object must define
// (glibc's libssp_nonshared.a does the same); it reports through the
// program's __stack_chk_fail (picolibc's: the message, then abort)
extern "C" [[noreturn]] void __stack_chk_fail();

extern "C" [[noreturn]] __attribute__((visibility("hidden"))) void __stack_chk_fail_local()
{
	__stack_chk_fail();
}
