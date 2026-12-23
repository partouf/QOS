// LLVM on QOS (ports/llvm): POSIX functions LLVM's Support library links
// that libposix doesn't have (yet), for this port only. Each does what it
// can on QOS today; none is a full implementation, so none belongs in
// libposix as it is:
//   alarm          QOS sends no signals: no alarm is ever raised, so a
//                  timeout of llvm::sys::ExecuteAndWait isn't enforced
//                  (clang's driver uses none)
//   getsid         every process counts as alive, in session 0: a stale
//                  lock file of a module cache (LockFileManager) is never
//                  taken over, only waited out
//   mprotect       accepted, not enforced, as libposix's mmap documents for
//                  its maps (memory from the heap); LLVM uses it for JIT
//                  memory, which clang and lld don't
//   posix_madvise  advice: taken and ignored, which POSIX allows
// Linked into clang and lld by ports/llvm/build.sh.

#include <sys/mman.h>
#include <sys/types.h>
#include <unistd.h>

extern "C" unsigned alarm(unsigned)
{
	return 0;
}

extern "C" pid_t getsid(pid_t)
{
	return 0;
}

extern "C" int mprotect(void *, size_t, int)
{
	return 0;
}

extern "C" int posix_madvise(void *, size_t, int)
{
	return 0;
}
