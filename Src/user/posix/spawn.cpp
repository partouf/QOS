// posix_spawn (<spawn.h>): QOS starts programs with programs::run
// (qos/runtime/programs.h), on a processor of their own, and has no way
// yet to hand a program its descriptors, environment or signal settings,
// so posix_spawn and posix_spawnp fail with ENOSYS. The attribute and
// file action objects keep nothing (they are null), so code that builds
// them before spawning (libuv) gets as far as the spawn itself.
#include <errno.h>
#include <spawn.h>

int posix_spawn(pid_t *__restrict, const char *__restrict, const posix_spawn_file_actions_t *,
	const posix_spawnattr_t *__restrict, char *const[], char *const[])
{
	return ENOSYS;
}

int posix_spawnp(pid_t *__restrict, const char *__restrict, const posix_spawn_file_actions_t *,
	const posix_spawnattr_t *__restrict, char *const[], char *const[])
{
	return ENOSYS;
}

int posix_spawn_file_actions_init(posix_spawn_file_actions_t *actions)
{
	*actions = nullptr;
	return 0;
}

int posix_spawn_file_actions_destroy(posix_spawn_file_actions_t *)
{
	return 0;
}

int posix_spawn_file_actions_addopen(posix_spawn_file_actions_t *__restrict, int, const char *__restrict, int, mode_t)
{
	return 0;
}

int posix_spawn_file_actions_adddup2(posix_spawn_file_actions_t *, int, int)
{
	return 0;
}

int posix_spawn_file_actions_addclose(posix_spawn_file_actions_t *, int)
{
	return 0;
}

int posix_spawnattr_init(posix_spawnattr_t *attributes)
{
	*attributes = nullptr;
	return 0;
}

int posix_spawnattr_destroy(posix_spawnattr_t *)
{
	return 0;
}

int posix_spawnattr_setflags(posix_spawnattr_t *, short)
{
	return 0;
}

int posix_spawnattr_setsigmask(posix_spawnattr_t *__restrict, const sigset_t *__restrict)
{
	return 0;
}

int posix_spawnattr_setsigdefault(posix_spawnattr_t *__restrict, const sigset_t *__restrict)
{
	return 0;
}
